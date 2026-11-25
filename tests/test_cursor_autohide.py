"""Mouse cursor auto-hide (issues #143, #151): runtime/mk8/ui/cursor_autohide.inc compiled against a fake SDL. The
cursor hides after the idle delay only over a focused window with the F1 menu closed, shows on any mouse input or
focus loss, and MK8_CURSOR_AUTOHIDE=0 leaves it alone; toolchain/cursor_autohide.py wires it into ui_run."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'toolchain'))
import cursor_autohide

COMPILER = shutil.which('clang') or shutil.which('cc')

HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint64_t Uint64;
typedef struct SDL_Window SDL_Window;
enum { SDL_EVENT_KEY_DOWN = 1, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP,
       SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_MOUSE_LEAVE };
typedef struct { uint32_t type; } SDL_Event;
static Uint64 now = 1000;
static int shows, hides, menu_open, focused = 1;
static SDL_Window *window = (SDL_Window *)&now;
Uint64 SDL_GetTicks(void) { return now; }
bool SDL_ShowCursor(void) { shows++; return true; }
bool SDL_HideCursor(void) { hides++; return true; }
SDL_Window *SDL_GetMouseFocus(void) { return focused ? window : NULL; }
SDL_Window *SDL_GetKeyboardFocus(void) { return focused ? window : NULL; }
bool menu_is_open(void) { return menu_open; }
#include "cursor_autohide.inc"
static void send(uint32_t type) { SDL_Event e = {type}; mk8_cursor_event(&e); }
int main(int argc, char **argv) {
    if (argc > 1) {  // (MK8_CURSOR_AUTOHIDE=0 set by the test)
        now = 100000; mk8_cursor_idle(); now += 100000; mk8_cursor_idle();
        return hides == 0 ? 0 : 20;
    }
    mk8_cursor_idle();                       // (first pass starts the clock)
    now += 2999; mk8_cursor_idle();
    if (hides) return 1;                     // (not idle long enough)
    now += 1; mk8_cursor_idle();
    if (hides != 1) return 2;                // (3 s without mouse input)
    mk8_cursor_idle();
    if (hides != 1) return 3;                // (once)
    send(SDL_EVENT_KEY_DOWN);
    if (shows) return 4;                     // (keys and pads do not bring it back)
    send(SDL_EVENT_MOUSE_MOTION);
    if (shows != 1) return 5;                // (the mouse moves: shown at once)
    now += 5000; menu_open = 1; mk8_cursor_idle();
    if (hides != 1) return 6;                // (F1 menu open: stays)
    menu_open = 0; focused = 0; mk8_cursor_idle();
    if (hides != 1) return 7;                // (not over / not focused: stays)
    focused = 1; mk8_cursor_idle();
    if (hides != 2) return 8;
    send(SDL_EVENT_WINDOW_FOCUS_LOST);
    if (shows != 2) return 9;                // (alt-tab: the desktop gets a cursor)
    send(SDL_EVENT_WINDOW_FOCUS_LOST);
    if (shows != 2) return 10;               // (only when hidden)
    send(SDL_EVENT_MOUSE_WHEEL); now += 1000; mk8_cursor_idle();
    if (hides != 2) return 11;               // (wheel counts as input)
    return 0;
}
'''


class CursorAutohideTests(unittest.TestCase):
    def test_wiring_into_the_event_loop(self):
        upstream = ROOT/'upstream/smm2recomp/recomp/runtime/nvn/vulkan/device.c'
        if not upstream.is_file():
            self.skipTest('upstream checkout required')
        with tempfile.TemporaryDirectory() as folder:
            runtime = Path(folder)
            (runtime/'nvn/vulkan').mkdir(parents=True)
            shutil.copy(upstream, runtime/'nvn/vulkan/device.c')
            cursor_autohide.prepare(runtime)
            text = (runtime/'nvn/vulkan/device.c').read_text(encoding='utf-8')
            loop = text.index('int ui_run(void) {')
            self.assertLess(text.index('void mk8_cursor_idle(void) {'), loop)
            self.assertIn('extern void mk8_cursor_event(const SDL_Event *e);', text[loop:])
            event, menu = text.index('mk8_cursor_event(&e);', loop), text.index('if (menu_handle_event(&e))', loop)
            self.assertLess(event, menu)
            self.assertLess(text.index('menu_apply_window_requests(window);', loop), text.index('mk8_cursor_idle();', loop))
            with self.assertRaises(ValueError):
                cursor_autohide.prepare(runtime)  # (applied twice)

    @unittest.skipUnless(COMPILER, 'C compiler required')
    def test_hides_when_idle_and_shows_on_mouse_input(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            (out/'harness.c').write_text(HARNESS, encoding='utf-8')
            exe = out/'harness'
            subprocess.run([COMPILER, '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function',
                            '-I', str(ROOT/'runtime/mk8/ui'), str(out/'harness.c'), '-o', str(exe)],
                           check=True, capture_output=True)
            self.assertEqual(subprocess.run([str(exe)]).returncode, 0)
            env = dict(os.environ, MK8_CURSOR_AUTOHIDE='0')
            self.assertEqual(subprocess.run([str(exe), 'off'], env=env).returncode, 0)


if __name__ == '__main__':
    unittest.main()
