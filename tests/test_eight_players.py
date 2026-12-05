"""Local multiplayer seats 1-8 (issue #261): the prepared runtime gives eight players a controller and every seat
array that is indexed by player is sized from the same count."""
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'toolchain'))
from host import prepare_host_sources
import eight_players


class EightPlayerTests(unittest.TestCase):
    def test_prepared_input_has_eight_seats(self):
        with tempfile.TemporaryDirectory() as folder:
            runtime = prepare_host_sources(ROOT/'upstream/smm2recomp/recomp', Path(folder))
            source = (runtime/'hle/input.c').read_text(encoding='utf-8')
            self.assertEqual(re.findall(r'#define EXTRA_PADS (\d+)', source), ['7'])
            # Arrays indexed by player or Npad id: never a fixed four.
            for declaration in ('SDL_JoystickID slots[1 + EXTRA_PADS][2];', 'static _Atomic uint64_t held[1 + EXTRA_PADS];',
                                'static _Atomic unsigned mk8_title_held_axes[1 + EXTRA_PADS];',
                                'SDL_JoystickID slots[1 + EXTRA_PADS][2], first, second;'):
                self.assertIn(declaration, source)
            self.assertNotIn('SDL_JoystickID slots[4][2]', source)
            # The settings page draws four names; the copy is bounded to them.
            self.assertIn('memcpy(out, mk8_slot_names, 4 * sizeof mk8_slot_names[0]);', source)
            self.assertIn('_Static_assert(1 + EXTRA_PADS <= MK8_MOTION_SLOTS', source)

    def test_boundary_is_checked(self):
        with tempfile.TemporaryDirectory() as folder:
            runtime = Path(folder)
            (runtime/'hle').mkdir()
            (runtime/'hle/input.c').write_text('#define EXTRA_PADS 5\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                eight_players.prepare(runtime)


if __name__ == '__main__':
    unittest.main()
