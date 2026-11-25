// Mouse cursor auto-hide (issues #143 and #151): the system cursor stayed over the game, in fullscreen too.
// After MK8_CURSOR_HIDE_MS (default 3000) without mouse input over the game window it is hidden; any mouse motion,
// button or wheel shows it again at once, so the mouse keeps working for the menus that use it. It stays visible
// while the F1 menu is open or the window is not focused. MK8_CURSOR_AUTOHIDE=0 keeps the cursor always shown.
// Main (event) thread only: SDL's cursor calls belong to the thread that pumps the window's events. The loop declares
// the two entry points where it calls them, like its other hooks, so tests that lift the loop out can stub them.
static Uint64 mk8_cursor_last_input;
static bool mk8_cursor_hidden;

static int mk8_cursor_hide_ms(void) {
    static int ms = -2;
    if (ms == -2) {
        const char *off = getenv("MK8_CURSOR_AUTOHIDE");
        const char *delay = getenv("MK8_CURSOR_HIDE_MS");
        ms = delay && atoi(delay) > 0 ? atoi(delay) : 3000;
        if (off && off[0] == '0') ms = -1;
    }
    return ms;
}

static void mk8_cursor_show(void) {
    if (!mk8_cursor_hidden) return;
    SDL_ShowCursor();
    mk8_cursor_hidden = false;
}

void mk8_cursor_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        mk8_cursor_last_input = SDL_GetTicks();
        mk8_cursor_show();
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        mk8_cursor_show();
        break;
    default: break;
    }
}

void mk8_cursor_idle(void) {
    int ms = mk8_cursor_hide_ms();
    if (ms < 0 || mk8_cursor_hidden) return;
    if (!mk8_cursor_last_input) mk8_cursor_last_input = SDL_GetTicks();
    if (SDL_GetTicks() - mk8_cursor_last_input < (Uint64)ms) return;
    if (menu_is_open() || !SDL_GetMouseFocus() || !SDL_GetKeyboardFocus()) return;
    if (SDL_HideCursor()) mk8_cursor_hidden = true;
}
