"""Portuguese as a game language (issue #139).

The game's RomFS carries European Portuguese text (regionEU/EUpt, see ctgp_pack.LANGUAGES) and picks it when the
system language it reads back is "pt", as on the console. The upstream settings list stops at 12 languages without
it, so the build copy appends "pt" (index 12: saved settings name the code, not the index, so the earlier entries
keep their meaning) and lets a Portuguese host locale select it under Auto on Linux.
"""
from pathlib import Path

PATCHES = {
    'settings.h': [
        ('enum { LANG_AUTO = 0, N_LANGUAGES = 12 };', 'enum { LANG_AUTO = 0, N_LANGUAGES = 13 };  // MK8: + "pt" (#139)'),
    ],
    'settings.c': [
        ('"zh-CN", "zh-TW"};', '"zh-CN", "zh-TW", "pt"};'),
        ('"Chinese (Traditional)"};', '"Chinese (Traditional)", "Portuguese"};'),
        ('{"de", "de"}, {"it", "it"}, {"fr", "fr"}, {"es", "es"}};',
         '{"de", "de"}, {"it", "it"}, {"fr", "fr"}, {"es", "es"},\n'
         '                                                             {"pt", "pt"}};'),
    ],
}


def prepare(runtime: Path) -> None:
    for name, replacements in PATCHES.items():
        path = runtime/name
        text = path.read_text(encoding='utf-8')
        for old, new in replacements:
            if text.count(old) != 1:
                raise ValueError(f'{name}: game language table changed upstream')
            text = text.replace(old, new)
        path.write_text(text, encoding='utf-8')
