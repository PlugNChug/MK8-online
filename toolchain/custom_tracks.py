"""Identify course replacements using the 4.0.1 cup table. Never mount their whole RomFS."""
import re
import struct
from typing import NamedTuple

import ctgp_pack as ct
from variants import catalog, embedded


class Slot(NamedTuple):
    cup: int
    position: int
    folders: tuple
    label: int
    music: tuple
    picture: str

    @property
    def battle(self):
        return self.cup == 24

    @property
    def dlc(self):
        return 12 <= self.cup < 24


CUPS = ct.BASE_CUPS + ct.BCP_CUPS
SLOTS = {}
for c, (_, _, courses) in enumerate(CUPS):
    for i, (directory, label, music, *picture) in enumerate(courses):
        folders = directory if isinstance(directory, tuple) else (directory,)
        stems = music if isinstance(music, tuple) else (music,)
        key = 'Du_Animal' if len(folders) > 1 else folders[0]
        SLOTS[key] = Slot(c, i, folders, label, stems, picture[0] if picture else key)
BATTLE_MODES = ('balloon', 'bombhei', 'coin', 'keidoro', 'shine')
for i, key in enumerate(ct.COURSE_ORDER[67 - 16:75 - 16]):
    picture = 'Bu_BattleStudium' if key == 'Bu_BattleStadium' else key
    SLOTS[key] = Slot(24, i, (key,), 11401 + i, (), picture)
assert len(SLOTS) == 104


def objects(path):
    """Read only the root MapObjResList from the little-endian course BYAML."""
    if not 20 <= path.stat().st_size <= 8 << 20:
        raise ValueError('Invalid course map size')
    data = path.read_bytes()
    if data[:4] != b'YB\x01\x00' or len(data) > 8 << 20:
        raise ValueError('Unsupported course map')

    def word(offset):
        if offset + 4 > len(data):
            raise ValueError('Truncated course map')
        return struct.unpack_from('<I', data, offset)[0]

    def length(offset, kind):
        v = word(offset)
        if v & 255 != kind or v >> 8 > 16384:
            raise ValueError('Unexpected course map table')
        return v >> 8

    def string(table, index):
        if index >= length(table, 0xc2):
            raise ValueError('Invalid course string index')
        start = table + word(table + 4 + 4 * index)
        end = table + word(table + 8 + 4 * index)
        if not start < end <= len(data) or end - start > 256 or data[end - 1]:
            raise ValueError('Invalid course string')
        return data[start:end - 1].decode('utf-8')

    # The optional path table adds a fourth offset to the header.
    keys, values = word(4), word(8)
    root = word(16 if keys == 20 else 12)
    for i in range(length(root, 0xc1)):
        offset = root + 4 + 8 * i
        entry = word(offset)
        if string(keys, entry & 0xffffff) != 'MapObjResList':
            continue
        if entry >> 24 != 0xc0:
            raise ValueError('Invalid map resource list')
        array = word(offset + 4)
        count = length(array, 0xc0)
        if data[array + 4:array + 4 + count] != b'\xa0' * count:
            raise ValueError('Invalid map resource name')
        start = array + 4 + ((count + 3) & ~3)
        names = {string(values, word(start + 4 * j)) for j in range(count)}
        if any(not re.fullmatch(r'[a-zA-Z0-9_-]{1,96}', name) for name in names):
            raise ValueError('Invalid map resource path')
        return names
    return set()


def names(source, rom, region, keys):
    """Keep matching titles in a renamed cup. Ignore an unchanged language archive."""
    result = {}
    for lang in dict.fromkeys((region, 'USen', 'EUen')):
        rel = f'UI/{lang}/message.sarc'
        path = catalog.safe(source, rel)
        base = catalog.safe(rom, rel) if path else None
        if not base:
            continue
        try:
            read, default = embedded.messages(path), embedded.messages(base)
        except embedded.INVALID:
            continue
        found = {}
        for key in keys:
            try:
                title = read(key).strip()
                if catalog.valid_label(title):
                    found[key] = title, default(key).strip()
            except embedded.INVALID:
                continue
        renamed = {k for k, (title, original) in found.items() if title != original}
        renamed.update(k for cup, _, slots in CUPS if cup in renamed for _, k, *_ in slots)
        for key, (title, _) in found.items():
            if key in renamed:
                result.setdefault(key, title)
        if len(result) == len(keys):
            break
    return result


def discover(source, rom, language):
    """Describe one installed mod, in cup order. UI-only and menu mods do not create courses."""
    course = catalog.safe(source, 'Course', folder=True)
    if not course:
        return []
    present = {}
    for key, slot in SLOTS.items():
        for folder in slot.folders:
            directory = catalog.safe(course, folder, folder=True)
            if not directory:
                continue
            maps = ['course_muunt.byaml']
            if slot.battle:
                maps.extend(f'{mode}_muunt.byaml' for mode in BATTLE_MODES)
            if any(catalog.safe(directory, f) for f in ['course_model.szs', 'course_kcl.szs', *maps]):
                present.setdefault(key, []).append(folder)
    if not present:
        return []
    display = embedded.game_names(rom, language)
    keys = {SLOTS[k].label for k in present}
    keys.update(CUPS[SLOTS[k].cup][0] for k in present if not SLOTS[k].battle)
    titles = names(source, rom, embedded.region(language), keys)
    rows = []
    for key, folders in present.items():
        slot = SLOTS[key]
        refs = set()
        for folder in folders:
            modes = BATTLE_MODES if slot.battle else ('course',)
            for mode in modes:
                rel = f'Course/{folder}/{mode}_muunt.byaml'
                path = catalog.safe(source, rel) or catalog.safe(rom, rel)
                if path:
                    refs.update(objects(path))
        shared = sorted(n for n in refs if catalog.safe(source, 'MapObj/' + n, folder=True))
        preview = f'UI/cmn/menu/ym_CoursePict_{slot.picture}_00^u.bntx'
        rows.append(dict(id=key, base=display(slot.label), name=titles.get(slot.label),
                         cup=None if slot.battle else titles.get(CUPS[slot.cup][0]),
                         dlc=slot.dlc, battle=slot.battle, folders=folders, objects=shared,
                         picture=bool(catalog.safe(source, preview))))
    return rows
