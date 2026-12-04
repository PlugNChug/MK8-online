"""Derive Camera panels from MK8 4.0.1's own wide driving-assist button."""

import hashlib
import struct

RACE_SHA256 = 'fc0cf13f8d3ce2f93d916f6645aa3171b5b1780b281ca1434a2b94050815c3a4'
KART_LAYOUTS = {'mn_CharaKartSlct_Single': 1, 'mn_CharaKartSlct_WiFi': 2, 'mn_CharaKartSlct_Multi': 4}
PAUSE_LAYOUT = 'rc_Pause_Sg_00'
BUTTON = 'rc_L_SwitchBtnText_00'
STICK = 'NXBtnIconStick_00^q'
ARROWS = 'tc_BackArrow_Base_00^s'
STICK_SLOT = 'HandleAssistPic_00^s'
ARROW_SLOT = 'HandleAssistPic_01^s'
PRIVATE_ARROW = 'CamArrow_00^s'
BEGIN = b'pas1\x08\0\0\0'
END = b'pae1\x08\0\0\0'


def _name(section):
    return section[12:36].partition(b'\0')[0].decode('ascii')


def _pane_index(parts, kind, name):
    matches = [i for i, section in enumerate(parts) if section[:4] == kind and _name(section) == name]
    if len(matches) != 1:
        raise ValueError(f'Camera layout expected one {name} pane')
    return matches[0]


def _children_end(parts, parent):
    first = parent+1
    if parts[first][:4] == b'usd1':
        first += 1
    if parts[first] != BEGIN:
        raise ValueError('Camera layout parent has no children')
    depth = 0
    for i in range(first, len(parts)):
        depth += (parts[i] == BEGIN) - (parts[i] == END)
        if not depth:
            return i
    raise ValueError('Unbalanced Camera layout')


def _layout(original, parts):
    header = bytearray(original[:20])
    struct.pack_into('<IH', header, 12, 20+sum(map(len, parts)), len(parts))
    return bytes(header) + b''.join(parts)


def _pack_yaz0(items):
    from settings_layout import pack_entries
    packed = pack_entries(items)
    return b'Yaz0' + struct.pack('>I', len(packed)) + bytes(8) + b''.join(
        b'\xff'+packed[i:i+8] for i in range(0, len(packed), 8)
    )


def _text(template, name, default, x, y, width, size):
    # The stock text box uses a fixed UTF-16 buffer starting at 0xa8.
    offset, = struct.unpack_from('<I', template, 100)
    if offset != 168 or offset+struct.unpack_from('<H', template, 84)[0] != len(template):
        raise ValueError('Camera label font layout changed')
    encoded = (default+'\x00').encode('utf-16-le').ljust(96, b'\0')
    out = bytearray(template[:offset])+encoded
    out[12:36] = name.encode().ljust(24, b'\0')
    struct.pack_into('<I', out, 4, len(out))
    struct.pack_into('<2f', out, 44, x, y)
    struct.pack_into('<2f', out, 76, width, 32)
    struct.pack_into('<2H', out, 84, len(encoded), len(encoded))
    struct.pack_into('<2f', out, 112, size*.82, size)
    return out


def _art_resources(archive):
    from settings_layout import entries, sections, yaz0
    resources = [value for _, _, value in entries(yaz0(archive))]
    layout, = [value for value in resources if value[:4] == b'FLYT']
    texture, = [value for value in resources if value[:4] == b'BNTX']
    return [s for _, s in sections(layout)], texture


def _picture(parts, source, name, x, size, material):
    picture = bytearray(parts[_pane_index(parts, b'pic1', source)])
    picture[12:36] = name.encode().ljust(24, b'\0')
    struct.pack_into('<2f', picture, 44, x, 23)
    struct.pack_into('<2f', picture, 68, 1, 1)
    struct.pack_into('<2f', picture, 76, size, size)
    struct.pack_into('<H', picture, 100, material)
    return picture


def _materials(table):
    count, = struct.unpack_from('<H', table, 8)
    offsets = struct.unpack_from(f'<{count}I', table, 12)
    return [table[lo:hi] for lo, hi in zip(offsets, (*offsets[1:], len(table)))]


def _material_table(table, materials):
    offset = 12+4*len(materials)
    out = bytearray(table[:12])
    for material in materials:
        out += struct.pack('<I', offset)
        offset += len(material)
    out += b''.join(materials)
    struct.pack_into('<IH', out, 4, len(out), len(materials))
    return out


def _replace_art(art, donor, name, slot, alias, dimensions):
    from settings_layout import rename_texture, texture
    source_at, source_pixels, source_size = texture(donor, name)
    target_at, target_pixels, slot_size = texture(art, slot)
    if source_size > slot_size or struct.unpack_from('<2I', donor, source_at+36) != dimensions:
        raise ValueError(f'Camera artwork does not match its private slot: {name}')
    art[target_at+16:target_at+96] = donor[source_at+16:source_at+96]
    art[target_pixels:target_pixels+source_size] = donor[source_pixels:source_pixels+source_size]
    rename_texture(art, target_at, alias)


def _camera_button(archive, control, back, name):
    from settings_layout import entries, name_hash, sections, yaz0
    src = {key: value for key, _, value in entries(yaz0(archive))}
    original = src[name_hash('blyt/'+BUTTON+'.bflyt')]
    parts = [s for _, s in sections(original)]
    root = _pane_index(parts, b'pan1', 'RootPane')
    blur = _pane_index(parts, b'wnd1', 'W_Blur_01')
    face = _pane_index(parts, b'pan1', 'N_IconText_00')
    face_end = _children_end(parts, face)
    template = parts[_pane_index(parts, b'txt1', 'T_BtnText_00')]
    tables = [s for s in parts[:root] if s[:4] in (b'lyt1', b'txl1', b'fnl1', b'mat1')]
    txl = next(i for i, s in enumerate(tables) if s[:4] == b'txl1')
    for slot, alias in ((STICK_SLOT, STICK), (ARROW_SLOT, PRIVATE_ARROW)):
        old = slot.encode()+b'\0'
        replacement = (alias.encode()+b'\0').ljust(len(old), b'\0')
        if tables[txl].count(old) != 1 or len(replacement) != len(old):
            raise ValueError(f'Camera selector texture slot changed: {slot}')
        tables[txl] = tables[txl].replace(old, replacement)
    stick_parts, stick_texture = _art_resources(control)
    arrow_parts, arrow_texture = _art_resources(back)
    icon = _picture(stick_parts, 'P_Stick_00', 'P_CameraStick', 83, 33, 36)
    mi = next(i for i, s in enumerate(tables) if s[:4] == b'mat1')
    mats = _materials(tables[mi])
    donor_pane = 'P_Arrow_Base_00'
    donor = arrow_parts[_pane_index(arrow_parts, b'pic1', donor_pane)]
    donor_index, = struct.unpack_from('<H', donor, 100)
    donor_materials = _materials(next(s for s in arrow_parts if s[:4] == b'mat1'))
    material = bytearray(donor_materials[donor_index])
    if material[:28].partition(b'\0')[0] != donor_pane.encode() or struct.unpack_from('<H', material, 44)[0] != 0:
        raise ValueError('Back button arrow material changed')
    # The left and mirrored right arrow use the same private texture slot.
    struct.pack_into('<H', material, 44, 3)
    left = _picture(arrow_parts, donor_pane, 'P_CameraArrowL', 51, 25, len(mats))
    right = _picture(arrow_parts, donor_pane, 'P_CameraArrowR', 115, 25, len(mats))
    for offset in range(104, 136, 8):
        u, = struct.unpack_from('<f', right, offset)
        struct.pack_into('<f', right, offset, 1-u)
    mats.append(material)
    tables[mi] = _material_table(tables[mi], mats)
    # Keep the native bevel, blur, shadow and highlight. The assist-specific icons
    # and their animations belong to the original button and are left out.
    panes = [parts[root], BEGIN, *parts[blur:_children_end(parts, blur)+1],
             *parts[face:face_end+1],
             _text(template, 'T_CameraTitle', 'Camera', -82, 23, 140, 22),
             _text(template, 'T_CameraHint', '', 83, 23, 148, 19),
             left, right, icon, _text(template, 'T_CameraStick', 'R', 83, 23, 38, 20),
             _text(template, 'T_CameraMode', 'Third Person', 0, -20, 284, 26), END]
    files = [(key, value) for key, value in src.items() if value[:4] == b'BNTX']
    if len(files) != 1:
        raise ValueError('Camera button expected one native texture')
    key, art = files[0]
    art = bytearray(art)
    _replace_art(art, stick_texture, STICK, STICK_SLOT, STICK, (40, 40))
    _replace_art(art, arrow_texture, ARROWS, ARROW_SLOT, PRIVATE_ARROW, (44, 22))
    files[0] = key, bytes(art)
    files.append((name_hash('blyt/'+name+'.bflyt'), _layout(original, tables+panes)))
    return _pack_yaz0(files)


def _add_slots(archive, layout_name, button_name, count):
    from settings_layout import entries, name_hash, pane, sections, yaz0
    src = {key: value for key, _, value in entries(yaz0(archive))}
    key = name_hash('blyt/'+layout_name+'.bflyt')
    original = src[key]
    parts = [s for _, s in sections(original)]
    root = _pane_index(parts, b'pan1', 'RootPane')
    at = _children_end(parts, root)
    for seat in range(count):
        slot = bytearray(pane(b'prt1', f'L_CameraMode_0{seat}', reference=button_name, visible=False))
        struct.pack_into('<2f', slot, 76, 320, 100)
        parts.insert(at+seat, slot)
    src[key] = _layout(original, parts)
    return _pack_yaz0(src.items())


def _patch(archive, layouts, name, source, control, back):
    from settings_layout import entries, pack_entries
    contents = {key: value for key, _, value in entries(archive)}
    for layout, count in layouts.items():
        key = layout+'.szs'
        contents[key] = _add_slots(contents[key], layout, name, count)
    contents[name+'.szs'] = _camera_button(source, control, back, name)
    return pack_entries(contents.items())


def prepare(menu, common, imported_race):
    """Return private menu and pause archives while leaving game inputs intact."""
    from settings_layout import entries
    race = imported_race.read_bytes()
    if hashlib.sha256(race).hexdigest() != RACE_SHA256:
        raise ValueError('Camera selector requires verified MK8 4.0.1 race assets')
    originals = {key: value for key, _, value in entries(race)}
    button = originals[BUTTON+'.szs']
    control = originals['rc_Control_00.szs']
    back, = [value for key, _, value in entries(common) if key == 'cm_L_BackBtn_00.szs']
    return (_patch(menu, KART_LAYOUTS, 'mn_L_CameraMode_00', button, control, back),
            _patch(race, {PAUSE_LAYOUT: 4}, 'rc_L_CameraMode_00', button, control, back))
