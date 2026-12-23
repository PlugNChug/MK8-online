"""Course discovery and add-on routing. All fixtures are synthetic."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'toolchain'))
from tests.test_ctgp_pack import msbt, sarc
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
