"""Course discovery and add-on routing. All fixtures are synthetic."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'toolchain'), str(ROOT / 'tests')]
from test_ctgp_pack import bntx, msbt, sarc
import custom_tracks as tracks


def write(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_bytes(data)
    return path


def table(strings):
    header = 8 + len(strings) * 4
    data, offsets = b'', [header]
    for text in strings:
        data += text.encode() + b'\0'
        offsets.append(header + len(data))
    return struct.pack(f'<I{len(offsets)}I', 0xc2 | len(strings) << 8, *offsets) + data


def map_data(*objects):
    keys, values = table(['MapObjResList']), table(objects)
    root = 20 + len(keys) + len(values)
    types = b'\xa0' * len(objects) + bytes(-len(objects) % 4)
    return (struct.pack('<4s4I', b'YB\1\0', 20, 20 + len(keys), 0, root) + keys + values
            + struct.pack('<4I', 0x1c1, 0xc0000000, root + 12, 0xc0 | len(objects) << 8)
            + types + b''.join(struct.pack('<I', i) for i in range(len(objects))))


class TrackTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.local = Path(tmp.name)
        self.rom = self.local / 'game'
        self.mods = self.local / 'user-no-mii/mods'
        self.source = self.mods / 'Test Pack/romfs'
        self.labels = {str(s.label): 'Base ' + k for k, s in tracks.SLOTS.items()}
        self.labels.update({str(key): 'Base cup ' + icon for key, icon, _ in tracks.CUPS})
        self.labels['1501'] = 'Intro'
        self.messages(self.rom, self.labels)

    def messages(self, root, labels):
        return write(root / 'UI/USen/message.sarc', sarc({'Common.msbt': msbt(labels)}))

    def discover(self):
        return tracks.discover(self.source, self.rom, 'en')

    def test_title_art_or_an_unsupported_folder_is_not_a_course(self):
        self.messages(self.source, {'1401': 'Replacement'})
        for k in ('Gu_Menu', 'Fake', 'CT_01'):
            write(self.source / 'Course' / k / 'course_model.szs', b'model')
        write(self.source / 'Course/Gu_FirstCircuit/course_maptexture.bntx', b'map')
        self.assertEqual(self.discover(), [])

    def test_seasons_dlc_battle_and_named_slot_order(self):
        for key in reversed(list(tracks.SLOTS)):
            s = tracks.SLOTS[key]
            for folder in s.folders:
                write(self.source / 'Course' / folder / 'course_model.szs', b'model')
        write(self.source / 'UI/cmn/menu/ym_CoursePict_Bu_BattleStudium_00^u.bntx', b'art')
        self.messages(self.source, {'11720': 'Forest', '11605': 'Nature', '11406': 'Arena'})
        rows = self.discover()
        self.assertEqual(len(rows), 104)
        self.assertEqual(len(rows[43]['folders']), 4)
        self.assertEqual(sum(r['dlc'] for r in rows), 48)
        self.assertEqual(sum(r['battle'] for r in rows), 8)
        self.assertEqual((rows[67]['id'], rows[67]['name'], rows[67]['cup']), ('Cnsw_62', 'Forest', 'Nature'))
        self.assertEqual((rows[101]['name'], rows[101]['picture']), ('Arena', True))

    def test_only_resources_referenced_by_this_map(self):
        for key in ['Cloud', 'Ocean', 'Unused']:
            write(self.source / 'MapObj' / key / 'tree.bfres', b'model')
        write(self.source / 'Course/Gu_FirstCircuit/course_muunt.byaml', map_data('Ocean', 'BaseAsset'))
        write(self.source / 'Course/Gu_WaterPark/course_model.szs', b'model')
        write(self.rom / 'Course/Gu_WaterPark/course_muunt.byaml', map_data('Cloud'))
        self.messages(self.source, {'1301': 'Cup A', '1401': 'New', '1402': self.labels['1402']})
        rows = self.discover()
        self.assertEqual([r['objects'] for r in rows], [['Ocean'], ['Cloud']])
        self.assertEqual([r['name'] for r in rows], ['New', self.labels['1402']])
        self.assertEqual([r['cup'] for r in rows], ['Cup A', 'Cup A'])

    def test_malformed_optional_names_and_invalid_maps(self):
        path = write(self.source / 'Course/Gu_FirstCircuit/course_muunt.byaml', map_data('Object'))
        write(self.source / 'UI/USen/message.sarc', b'broken')
        self.assertIsNone(self.discover()[0]['name'])
        for bad in (b'bad', map_data('Object')[:-1], map_data('../escape'), map_data('a\\b'),
                    map_data('Object')[:16] + b'\xff' * 4):
            path.write_bytes(bad)
            with self.assertRaises(ValueError):
                self.discover()

    def test_ignore_outside_symlinks(self):
        write(self.local / 'outside/Gu_FirstCircuit/course_model.szs', b'model')
        self.source.mkdir(parents=True)
        try:
            (self.source / 'Course').symlink_to(self.local / 'outside', target_is_directory=True)
        except OSError:
            self.skipTest('symlinks unavailable')
        self.assertEqual(self.discover(), [])

    def cup(self, number=0):
        entries = []
        for k, slot in tracks.SLOTS.items():
            if slot.cup != number:
                continue
            for folder in slot.folders:
                base = self.rom / 'Course' / folder
                for resource in ('course_model.szs', 'course_kcl.szs', 'Course.bars', f'Course_{folder}.bars'):
                    write(base / resource, b'original')
                write(base / 'course_muunt.byaml', map_data('Cloud'))
            entries.append(tracks.Track(self.source, k, 'New ' + str(slot.position), 'Extra Cup'))
        return entries

    def plan(self, cups):
        menu = write(self.rom / 'UI/cmn/menu.sarc', b'original menu')
        with patch.object(tracks.ct, 'cup_select_add_icons', return_value=b'combined menu'):
            return tracks.plan(self.rom, menu, cups)

    def test_original_and_extra_coexist_and_unrelated_assets_stay_out(self):
        cup = self.cup(4)
        original = self.rom / 'Course/Gwii_MooMooMeadows/course_model.szs'
        custom = write(self.source / 'Course/Gwii_MooMooMeadows/course_model.szs', b'custom')
        write(self.source / 'UI/cmn/menu.sarc', b'incompatible')
        write(self.source / 'UI/cmn/common.sarc', b'ignored')
        write(self.source / 'Kart/Wing/test.szs', b'ignored')
        files, extra = self.plan([cup])
        self.assertEqual(extra, '30000=33:31000:TK000,38:31001:TK001,36:31002:TK002,35:31003:TK003')
        output = self.local / 'new'
        tracks.stage(output, files, extra)
        tree = output / 'romfs'
        self.assertEqual((tree / 'Course/TK000/course_model.szs').read_bytes(), b'custom')
        self.assertEqual((tree / 'Course/TK000/course_kcl.szs').read_bytes(), b'original')
        self.assertEqual((tree / 'Course/TK000/Course_TK000.bars').read_bytes(), b'original')
        self.assertEqual((tree / 'UI/cmn/menu.sarc').read_bytes(), b'combined menu')
        for key in ['Course/Gwii_MooMooMeadows', 'Kart', 'UI/cmn/common.sarc']:
            self.assertFalse((tree / key).exists())
        display = tracks.embedded.messages(tree / 'UI/USen/message.sarc')
        self.assertEqual([display(j) for j in [1441, 30000, 31000, 31100]],
                         [self.labels['1441'], 'Extra Cup', 'New 0', 'New 0'])
        with self.assertRaises(FileExistsError):
            tracks.stage(output, files, extra)
        self.assertEqual(original.read_bytes(), b'original')
        self.assertEqual(custom.read_bytes(), b'custom')

    def test_refuse_duplicate_slots_missing_assets_and_unsafe_titles(self):
        cup = self.cup()
        for bad in [[], cup[:2], [cup[0]] * 4, [cup[0]._replace(title='bad\0name'), *cup[1:]]]:
            with self.assertRaises(ValueError):
                self.plan([bad])
        (self.rom / 'Course/Gu_FirstCircuit/course_kcl.szs').unlink()
        with self.assertRaisesRegex(ValueError, 'course_kcl'):
            self.plan([cup])

    def test_optional_thumbnail_requires_a_bounded_single_course_texture(self):
        path = write(self.source / 'pic.bntx', b'garbage')
        image = lambda: tracks.texture(self.source, 'pic.bntx', picture=True)
        self.assertIsNone(image())
        tex = (0x2006, 304, 256, 3, bytes(304 * 256))
        path.write_bytes(bntx({'pic': tex}))
        self.assertEqual(image(), path)
        for data in (bntx({'pic': tex, 'more': tex}), bntx({'pic': (*tex[:3], 32, tex[4])}),
                     bntx({'pic': tex})[:-8], bntx({'pic': (0xb06, 8192, 1, 0, b'')})):
            path.write_bytes(data)
            self.assertIsNone(image())

    def test_files_only_redirect_during_this_courses_load(self):
        cup = self.cup()
        cup[0] = cup[0]._replace(shared=('Cloud',))
        sky = write(self.source / 'MapObj/Cloud/Sky.bfres', b'FRES')
        write(self.source / 'MapObj/Other/Other.bfres', b'FRES')
        write(self.source / 'MapObj/Cloud/config.json', b'{}')
        stream = write(self.source / f'Audio/Resource/Stream/pBGM_{cup[0].slot.music[0]}_N.bfstm', b'FSTM')
        files, _ = self.plan([cup])
        self.assertEqual({k: v for k, v in files.items() if 'MapObj/' in k or 'Stream/' in k},
                         {'Course/TK000/MapObj/Cloud/Sky.bfres': sky, 'Audio/Resource/Stream/TK000_N.bfstm': stream})
        cup[0] = cup[0]._replace(shared=('../outside',))
        with self.assertRaisesRegex(ValueError, 'scenery'):
            self.plan([cup])
