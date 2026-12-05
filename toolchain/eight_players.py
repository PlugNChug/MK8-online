"""Local multiplayer with up to eight controllers (issue #261, 5-8 player split screen).

Host side: the pinned runtime gives players 2-4 their own controllers (EXTRA_PADS 3). MK8 4.0.1 already names Npad
ids No.1-No.8 and asks the controller support applet for min = max = N players. Players 2-8 now get a controller
each, in the order they connect; the MK8 seat code (title claim, controller editor, motion, rumble, sensors) is sized
by EXTRA_PADS. The settings page still edits the first four seats.

With four or fewer players nothing changes: the game asks for at most four players and reads Npad ids 0-3.
"""

SEATS = 8
UPSTREAM_PADS = '#define EXTRA_PADS 3\n'


def prepare(runtime):
    source = runtime/'hle/input.c'
    text = source.read_text(encoding='utf-8')
    if text.count(UPSTREAM_PADS) != 1:
        raise ValueError('Extra controller count changed upstream: hle/input.c')
    source.write_text(text.replace(UPSTREAM_PADS, f'#define EXTRA_PADS {SEATS - 1}  // MK8 (toolchain/eight_players.py)\n'),
                      encoding='utf-8')
