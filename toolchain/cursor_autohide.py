"""Mouse cursor auto-hide (issues #143, #151): runtime/mk8/ui/cursor_autohide.inc goes into the Vulkan backend's
event loop (nvn/vulkan/device.c ui_run, the thread that pumps SDL events): every event reaches mk8_cursor_event and
each loop pass calls mk8_cursor_idle."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT/'runtime/mk8/ui/cursor_autohide.inc'
LOOP = 'int ui_run(void) {\n'
EVENT = '            if (menu_handle_event(&e)) continue;\n'
IDLE = '        menu_apply_window_requests(window);\n'


def prepare(runtime: Path) -> None:
    path = runtime/'nvn/vulkan/device.c'
    text = path.read_text(encoding='utf-8')
    if 'mk8_cursor_event(' in text:
        raise ValueError('device.c already has the cursor auto-hide')
    for marker in (LOOP, EVENT, IDLE):
        if text.count(marker) != 1:
            raise ValueError('device.c event loop changed upstream')
    text = text.replace(LOOP, SOURCE.read_text(encoding='utf-8') + '\n' + LOOP)
    # (declared at the call, like the loop's other hooks, so tests that lift the loop out can stub them)
    text = text.replace(EVENT, '            extern void mk8_cursor_event(const SDL_Event *e);  // MK8 (toolchain/cursor_autohide.py)\n'
                               '            mk8_cursor_event(&e);\n' + EVENT)
    text = text.replace(IDLE, IDLE + '        extern void mk8_cursor_idle(void);  // MK8 (toolchain/cursor_autohide.py)\n'
                                     '        mk8_cursor_idle();\n')
    path.write_text(text, encoding='utf-8')
