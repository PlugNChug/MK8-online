// SDL enumerates each horizontal half separately. Read a pair in its upright orientation.
static SDL_Gamepad *mk8_partner[1 + EXTRA_PADS];
static struct { SDL_JoystickID device; uint32_t buttons; } mk8_shortcut[1 + EXTRA_PADS];
extern bool mk8_settings_shared_race(void);
extern bool mk8_settings_solo_race(void);
extern bool mk8_settings_one_player(void);

// The guest samples each pad several times per presentation. Start timing a released
// standalone pause button only once its player actually reads it.
static SDL_SpinLock mk8_pause_lock;
static struct Mk8PausePulse {
    unsigned pending, visible;
    uint64_t first_frame;
} mk8_pause[1 + EXTRA_PADS];

static void mk8_reset_pause(unsigned player) {
    SDL_LockSpinlock(&mk8_pause_lock);
    mk8_pause[player] = (struct Mk8PausePulse){0};
    SDL_UnlockSpinlock(&mk8_pause_lock);
}

static unsigned mk8_read_pause(unsigned player) {
    extern uint64_t renderer_present_count(void);
    SDL_LockSpinlock(&mk8_pause_lock);
    struct Mk8PausePulse *pulse = &mk8_pause[player];
    if (!mk8_settings_shared_race()) {
        *pulse = (struct Mk8PausePulse){0};
    } else if (pulse->pending || pulse->visible) {
        uint64_t frame = renderer_present_count();
        if (frame - pulse->first_frame > 1) pulse->visible = 0;
        if (pulse->pending) {
            pulse->visible |= pulse->pending;
            pulse->pending = 0;
            pulse->first_frame = frame;
        }
    }
    unsigned visible = pulse->visible;
    SDL_UnlockSpinlock(&mk8_pause_lock);
    return visible;
}

// Filter the two guest pause actions only. A paddle remapped to Plus, or Back
// remapped to a held driving action, retains its ordinary binding behavior.
static unsigned mk8_pause_bindings(uint32_t host) {
    unsigned buttons = 0;
    for (int i = BIND_PLUS; i <= BIND_MINUS; ++i) {
        int source = g_bind_pad[i];
        if ((source == SDL_GAMEPAD_BUTTON_BACK || source == SDL_GAMEPAD_BUTTON_START) &&
            (host & (1u << source))) buttons |= 1u << i;
    }
    return buttons;
}

#include "paired_input.h"
#include "controller_edit.h"
#include "ui/menu_language.h"

static void SDLCALL mk8_wii_close(void *unused, void *value) {
    Mk8WiiWake *wake = value;
    if (wake->hid) SDL_hid_close(wake->hid);
    SDL_free(wake);
}

static SDL_hid_device *mk8_wii_open_sticks(SDL_Gamepad *device) {
    const char *path = SDL_GetJoystickPathForID(SDL_GetGamepadID(device));
    return path ? SDL_hid_open_path(path) : NULL;
}

static void mk8_wii_begin(SDL_Gamepad *device, bool sticks) {
    if (mk8_wii_wake(device)) return;
    Mk8WiiWake *wake = SDL_calloc(1, sizeof *wake);
    if (!wake) return;
    // SDL's Wii driver uses the first sample as center even at full lock.
    if (sticks && !SDL_IsJoystickVirtual(SDL_GetGamepadID(device))) {
        wake->hid = mk8_wii_open_sticks(device);
        if (!wake->hid) LOG("[input] Wii id=%u raw stick unavailable, using SDL\n", SDL_GetGamepadID(device));
    }
    wake->opened = SDL_GetTicks();
    SDL_SetPointerPropertyWithCleanup(SDL_GetGamepadProperties(device), "mk8.wii.wake", wake, mk8_wii_close, NULL);
}

// Report 0x3d carries LX, RX, LY, RY as little-endian 12-bit values. Never learn a held turn.
static bool mk8_wii_report(Mk8WiiWake *wake, const Uint8 *report, int size) {
    if (size != 22 || report[0] != 0x3d) return false;
    int raw[4];
    for (int i = 0; i < 4; ++i) {
        static const int offsets[] = {1, 5, 3, 7};
        int offset = offsets[i];
        raw[i] = report[offset] | (report[offset+1] << 8);
        if (raw[i] <= 0 || raw[i] >= 4095) return false;
    }
    for (int i = 0; i < 4; ++i) {
        if (!wake->center[i]) {
            if (abs(raw[i] - 2048) > 160) {
                wake->stable[i] = 0;
                wake->corrected = true;
                continue;
            }
            if (abs(raw[i] - wake->candidate[i]) > 16) {
                wake->candidate[i] = raw[i];
                wake->stable[i] = 0;
            }
            if (++wake->stable[i] < 6) continue;
            wake->center[i] = raw[i];
        }
        // Match SDL's 100-unit dead zone and nominal 1000..3000 travel.
        int delta = raw[i] - wake->center[i];
        int range = delta < 0 ? wake->center[i] - 1000 : 3000 - wake->center[i];
        int value = SDL_clamp(abs(delta) - 100, 0, range - 100) * 32767 / (range - 100);
        wake->axis[i] = ((delta < 0) != (i & 1)) ? -value : value;
    }
    return true;
}

// SDL 3.4.18 requests 0x32 without sensors and 0x35 with sensors. MotionPlus
// interleaves gyro packets in the extension bytes of 0x35.
static bool mk8_nunchuk_report(Mk8WiiWake *wake, const Uint8 *report, int size) {
    if (size != 11 && size != 22) return false;
    const Uint8 *xy;
    if (report[0] == 0x32) xy = report + 3;
    else if (report[0] == 0x35 && size == 22) {
        xy = report + 6;
        if (wake->motion && (!(xy[4] & 1) || (xy[5] & 3))) return false;
    } else return false;
    if ((!xy[0] && !xy[1]) || (xy[0] == 255 && xy[1] == 255)) return false;
    if (!wake->last)
        LOG("[input] Nunchuk initial raw=(%u,%u) report=0x%02x\n", xy[0], xy[1], report[0]);
    if (!wake->center[0]) {
        if (abs(xy[0]-128)>10 || abs(xy[1]-128)>10) {
            wake->stable[0]=0;
            wake->corrected=true;
        } else {
            if (abs(xy[0]-wake->candidate[0])>2 || abs(xy[1]-wake->candidate[1])>2) {
                wake->candidate[0]=xy[0];
                wake->candidate[1]=xy[1];
                wake->stable[0]=0;
            }
            if (++wake->stable[0]==6) {
                wake->center[0]=xy[0];
                wake->center[1]=xy[1];
                LOG("[input] Nunchuk settled center=(%u,%u)\n", xy[0], xy[1]);
            }
        }
    }
    // Honor a held turn immediately. Only a stable, released stick can refine the midpoint.
    for (int i=0;i<2;i++) {
        int center=wake->center[i] ? wake->center[i] : 128;
        int delta=xy[i]-center;
        int travel=(delta<0 ? center-40 : 215-center)-10;
        int value=SDL_clamp(abs(delta)-10,0,travel)*32767/travel;
        wake->axis[i]=((delta<0) != (i==1)) ? -value : value;
    }
    return true;
}

static bool mk8_wii_poll(SDL_Gamepad *device) {
    Mk8WiiWake *wake = mk8_wii_wake(device);
    if (!wake || (!wake->hid && !wake->lost_at)) return false;
    Uint64 now = SDL_GetTicks();
    if (!wake->hid && (now < wake->retry_at || !SDL_GamepadConnected(device))) return false;
    bool was_corrected = wake->corrected;
    Uint8 report[64];
    int count = 0;
    // The F1 drift meter reads these axes under the same lock on the render thread.
    SDL_LockJoysticks();
    if (!wake->hid) {
        wake->hid = mk8_wii_open_sticks(device);
        if (!wake->hid) {
            wake->retry_at = now + 1000;
            SDL_UnlockJoysticks();
            return false;
        }
        wake->retry_at = now;
    }
    for (int n = 0; n < 64; ++n) {
        count = SDL_hid_read_timeout(wake->hid, report, sizeof report, 0);
        if (count <= 0) break;
        if (wake->nunchuk ? mk8_nunchuk_report(wake, report, count) : mk8_wii_report(wake, report, count)) {
            if (wake->lost_at) {
                LOG("[input] Nunchuk t=%llu ms id=%u raw reports resumed after %llu ms\n",
                    (unsigned long long)now, SDL_GetGamepadID(device), (unsigned long long)(now-wake->lost_at));
                wake->lost_at = wake->retry_at = 0;
                wake->refresh_attempted = false;
            }
            wake->last = now;
        }
    }
    Uint64 since = wake->lost_at ? wake->retry_at : wake->last ? wake->last : wake->opened;
    bool lost = count < 0 || now - since > 250;
    if (lost && wake->nunchuk) {
        if (!wake->lost_at) {
            wake->lost_at = now;
            LOG("[input] Nunchuk t=%llu ms id=%u raw %s after %llu ms, SDL last=%llu ms, %s; retrying\n",
                (unsigned long long)now, SDL_GetGamepadID(device), count<0 ? "read error" : "timeout",
                (unsigned long long)(now-since), (unsigned long long)wake->last_sdl,
                wake->corrected ? "stick neutral" : "using SDL");
        }
        SDL_hid_close(wake->hid);
        wake->hid = NULL;
        wake->retry_at = now + 1000;
        memset(wake->axis,0,sizeof wake->axis);
        wake->stable[0] = 0;
        SDL_UnlockJoysticks();
        return true;
    }
    bool settled = wake->last && !wake->lost_at && !wake->sdl_centered &&
                   now - wake->opened >= 80 && (!wake->nunchuk || wake->center[0]);
    if (!lost && !wake->corrected && settled) {
        for (int i = 0; i < (wake->nunchuk ? 2 : 4); ++i)
            if (abs(SDL_GetGamepadAxis(device, (SDL_GamepadAxis)i)) > 4000)
                wake->corrected = true;
    }
    if (lost || (!wake->corrected && settled)) {
        LOG("[input] %s id=%u sticks: %s, using SDL\n", wake->nunchuk ? "Nunchuk" : "Wii U Pro",
            SDL_GetGamepadID(device), lost ? "raw reports lost" : "centered");
        // Keep monitoring both feeds on a centered Nunchuk, even while SDL steers.
        if (wake->nunchuk) wake->sdl_centered = true;
        else {
            SDL_hid_close(wake->hid);
            wake->hid = NULL;
        }
    } else if (!was_corrected && wake->corrected)
        LOG("[input] %s id=%u sticks: using physical center after displaced start\n",
            wake->nunchuk ? "Nunchuk" : "Wii U Pro", SDL_GetGamepadID(device));
    SDL_UnlockJoysticks();
    return true;
}

static _Atomic enum Mk8RemoteGrip remote_grips[1 + EXTRA_PADS];
enum Mk8RemoteGrip mk8_remote_grip(unsigned seat) {
    return seat < SDL_arraysize(remote_grips) ? remote_grips[seat] : MK8_NO_REMOTE;
}

bool mk8_remote_active(unsigned seat) {
    return mk8_remote_grip(seat) != MK8_NO_REMOTE;
}

static bool mk8_remote_default_minus(const int16_t *buttons) {
    return buttons[BIND_Y] == SDL_GAMEPAD_BUTTON_WEST && buttons[BIND_X] == SDL_GAMEPAD_BUTTON_NORTH;
}

// Synthetic axes belong to game input only. F1 reads the physical axes on another thread.
static int mk8_drive_axis(SDL_Gamepad *left, SDL_Gamepad *right, SDL_GamepadAxis axis) {
    Mk8WiiWake *wake = mk8_wii_wake(left);
    if (wake && axis == SDL_GAMEPAD_AXIS_LEFTX && wake->steer) return wake->steer;
    if (wake && axis == SDL_GAMEPAD_AXIS_LEFTY && wake->pitch) return wake->pitch;
    return mk8_gamepad_axis(left, right, axis);
}

// Keep the role chosen at press time when the driver lifts off the accelerator.
static Uint32 mk8_wii_drive(Mk8WiiWake *wake, Uint32 host, bool automatic, bool wheel) {
    const Uint32 gas = 1u << SDL_GAMEPAD_BUTTON_EAST, brake = 1u << SDL_GAMEPAD_BUTTON_SOUTH;
    const Uint32 drift = 1u << SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, down = 1u << SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    const Uint32 item = 1u << SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, rear = 1u << SDL_GAMEPAD_BUTTON_NORTH;
    const Uint32 up = 1u << SDL_GAMEPAD_BUTTON_DPAD_UP, left = 1u << SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    const Uint32 right = 1u << SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    Uint32 pressed = host & (wake->nunchuk ? brake : brake | drift);
    Uint32 fresh = pressed & ~(wake->drift | wake->brake);
    Uint32 hop = host & gas ? fresh : automatic ? fresh & (wake->nunchuk ? brake : drift) : 0;
    wake->drift = (wake->drift & pressed) | hop;
    wake->brake = (wake->brake & pressed) | (fresh & ~hop);
    bool slowing = wake->brake || pressed == (brake | drift) || (wake->nunchuk && (host & down));
    if (wake->nunchuk) {
        if (host & drift) host |= rear; // C
        host &= ~down;
    } else {
        // Keep aim through the release of a dragged item. A new neutral press cancels it.
        int aim = !!(host & down) - !!(host & up);
        Uint64 now = SDL_GetTicks();
        if (wheel && aim) wake->aim_until = now + 50;
        if (!wheel || (host & (up | down | left | right)) || now >= wake->aim_until)
            wake->pitch = aim * 32767;
        if (wheel) {
            if (host & item) host |= rear; // A
            host &= ~item;
            if (host & (up | down | left | right)) host |= item;
        } else {
            wake->steer = (!!(host & right) - !!(host & left)) * 32767;
        }
        host &= ~(up | down | left | right);
    }
    host &= ~(brake | drift);
    if (slowing) host |= brake;
    if (wake->drift || SDL_GetTicks() < wake->trick_until) host |= drift;
    return host;
}

static Uint32 mk8_wii_buttons(unsigned player, SDL_Gamepad *device, Uint32 host) {
    Mk8WiiWake *wake = mk8_wii_wake(device);
    bool remote = wake && SDL_GetBooleanProperty(SDL_GetGamepadProperties(device), "mk8.wii.remote", false);
    enum Mk8RemoteGrip grip = !remote ? MK8_NO_REMOTE : !bind_is_default(BIND_DEV_PAD) ? MK8_REMAPPED :
        wake->nunchuk ? MK8_NUNCHUK : wake->motion ? MK8_WHEEL : MK8_DIGITAL;
    if (remote_grips[player] != grip) remote_grips[player] = grip;
    if (!wake) return host;
    // Ignore wake presses until released, without swallowing later presses on other buttons.
    if (SDL_GetTicks() - wake->opened < 80) wake->held |= host;
    bool race = remote && grip != MK8_REMAPPED && mk8_remote_mode() == MK8_REMOTE_RACE;
    // Do not let a held drift or item toggle a driving assist on the first paused frame.
    if (!race) wake->held |= wake->race_held;
    wake->race_held = race ? host & ~((1u << SDL_GAMEPAD_BUTTON_START) | (1u << SDL_GAMEPAD_BUTTON_WEST)) : 0;
    wake->held &= host;
    host &= ~wake->held;
    wake->steer = 0;
    if (race) {
        unsigned assists = mk8_remote_assists(player);
        host = mk8_wii_drive(wake, host, assists & MK8_AUTO_ACCEL, grip == MK8_WHEEL && (assists & MK8_TILT));
    } else {
        wake->brake = wake->drift = 0;
        wake->pitch = 0;
    }
    const Uint32 minus = 1u << SDL_GAMEPAD_BUTTON_WEST;
    if (!remote || wake->nunchuk || !(host & minus) || !mk8_remote_default_minus(g_bind_pad)) {
        wake->minus = 0;
        return host;
    }
    // Choose once per press. Holding rear view through pause must not toggle tilt.
    if (!wake->minus) {
        enum Mk8RemoteMode mode = mk8_remote_mode();
        wake->minus = mode == MK8_REMOTE_RACE || mode == MK8_REMOTE_PARTS ?
            1u << SDL_GAMEPAD_BUTTON_NORTH : minus;
    }
    return (host & ~minus) | wake->minus;
}

// SDL still reports held shortcut buttons on every axis event after the menu consumes their press.
static uint32_t mk8_filter_shortcut(unsigned player, SDL_Gamepad *primary, uint32_t host) {
    host = mk8_wii_buttons(player, primary, host);
    uint32_t held = mk8_shortcut[player].buttons & host;
    if (held) {
        SDL_JoystickID id = mk8_shortcut[player].device;
        SDL_Gamepad *partner = mk8_partner[player];
        if ((!primary || SDL_GetGamepadID(primary) != id) && (!partner || SDL_GetGamepadID(partner) != id))
            held = 0;
    }
    mk8_shortcut[player].buttons = held;
    return host & ~held;
}
static bool mk8_paired_slot[1 + EXTRA_PADS];
static bool mk8_explicit_slots;
static bool mk8_title_extra_seats;
static unsigned mk8_reserved_seats;  // Disconnected owners retain their seat until they return or it is reassigned.
static _Atomic int mk8_startup_preset;  // 0 pending, 1 applied, -1 invalid
static void mk8_rumble_attach(int player, SDL_Gamepad *device);

// The SDL thread owns the gamepad handles. Publish only copied UTF-16 text to the guest UI.
static SDL_SpinLock mk8_name_lock;
static uint16_t mk8_slot_names[1 + EXTRA_PADS][80];

static bool mk8_wii_u_pro(SDL_Gamepad *device) {
    // Wii Remote Plus shares PID 0330. SDL identifies the Pro after probing the extension.
    if (SDL_GetGamepadVendor(device) != 0x057e || SDL_GetGamepadProduct(device) != 0x0330) return false;
    const char *name = SDL_GetJoystickName(SDL_GetGamepadJoystick(device));
    return name && !strcmp(name, "Nintendo Wii U Pro Controller");
}

static bool mk8_wii_remote(SDL_Gamepad *device, bool nunchuk) {
    Uint16 pid = SDL_GetGamepadProduct(device);
    if (SDL_GetGamepadVendor(device) != 0x057e || (pid != 0x0306 && pid != 0x0330)) return false;
    SDL_Joystick *j = SDL_GetGamepadJoystick(device);
    const char *name = SDL_GetJoystickName(j);
    return name && !strcmp(name, nunchuk ? "Nintendo Wii Remote with Nunchuk" : "Nintendo Wii Remote") &&
           SDL_GetNumJoystickButtons(j) == 26 && SDL_GetNumJoystickHats(j) == 0;
}

static void mk8_fix_wii_mapping(SDL_Gamepad *device) {
    if (mk8_wii_remote(device, true)) {
        SDL_JoystickID id = SDL_GetGamepadID(device);
        char *mapping = SDL_GetGamepadMappingForID(id);
        const char *stock = ",a:b0,b:b1,back:b4,dpdown:b12,dpleft:b13,dpright:b14,dpup:b11,guide:b5,"
                            "leftshoulder:b9,lefttrigger:a4,leftx:a0,lefty:a1,start:b6,x:b2,y:b3,";
        // SDL exposes Z as a digital trigger axis. Give Z and C the two shoulder actions.
        const char *upright = "*,*,a:b16,b:b15,x:b20,y:b17,back:b18,guide:b5,start:b19,"
                              "leftshoulder:+a4,rightshoulder:b9,leftx:a0,lefty:a1,"
                              "dpup:b22,dpdown:b23,dpleft:b24,dpright:b25,";
        bool nunchuk = mapping && strstr(mapping, upright+3);
        if (mapping && strstr(mapping, stock)) {
            nunchuk = SDL_SetGamepadMapping(id, upright);
            if (!nunchuk) LOG("[input] Nunchuk mapping failed: %s\n", SDL_GetError());
        }
        SDL_free(mapping);
        mk8_wii_begin(device, nunchuk);
        Mk8WiiWake *wake = mk8_wii_wake(device);
        if (!wake) return;
        wake->nunchuk = nunchuk;
        wake->motion = SDL_GamepadHasSensor(device, SDL_SENSOR_GYRO);
        SDL_SetBooleanProperty(SDL_GetGamepadProperties(device), "mk8.wii.remote", nunchuk);
        return;
    }
    if (mk8_wii_remote(device, false)) {
        mk8_wii_begin(device, false);
        Mk8WiiWake *wake = mk8_wii_wake(device);
        if (!wake) return;
        wake->motion = SDL_GamepadHasSensor(device, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(device, SDL_SENSOR_GYRO);
        // SDL's dedicated remote buttons 15–25 remain distinct from extension and hat bindings.
        SDL_JoystickID id = SDL_GetGamepadID(device);
        char *mapping = SDL_GetGamepadMappingForID(id);
        const char *stock = ",a:b0,b:b1,back:b4,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,"
                            "guide:b5,start:b6,x:b2,y:b3,";
        bool sideways = mapping && strstr(mapping, ",a:b17,b:b18,");
        if (mapping && strstr(mapping, stock)) {
            sideways = SDL_SetGamepadMapping(id, "*,*,a:b17,b:b18,x:b20,guide:b5,start:b19,"
                "leftshoulder:b15,rightshoulder:b16,dpup:b25,dpdown:b24,dpleft:b22,dpright:b23,");
            if (!sideways) LOG("[input] Wii Remote mapping failed: %s\n", SDL_GetError());
        }
        SDL_SetBooleanProperty(SDL_GetGamepadProperties(device), "mk8.wii.remote", sideways);
        SDL_free(mapping);
        return;
    }
    if (!mk8_wii_u_pro(device)) return;
    mk8_wii_begin(device, true);
    SDL_Joystick *stick = SDL_GetGamepadJoystick(device);
    if (SDL_GetNumJoystickHats(stick) != 0 || SDL_GetNumJoystickButtons(stick) != 15) return;
    // SDL 3.4.18 reports buttons 11–14 but binds them to a nonexistent hat.
    // Append after the hat: SDL_FixupHIDAPIMapping converts button-only bindings back to hats.
    SDL_JoystickID id = SDL_GetGamepadID(device);
    char *mapping = SDL_GetGamepadMappingForID(id);
    if (!mapping) return;
    const char *hats = ",dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,";
    if (strstr(mapping, hats) && !strstr(mapping, ",dpup:b")) {
        char *fixed = NULL;
        if (SDL_asprintf(&fixed, "%sdpdown:b12,dpleft:b13,dpright:b14,dpup:b11,", mapping) < 0 ||
            !SDL_SetGamepadMapping(id, fixed))
            LOG("[input] Wii U Pro D-pad mapping failed: %s\n", SDL_GetError());
        SDL_free(fixed);
    }
    SDL_free(mapping);
}

static const char *mk8_attached_name(SDL_Gamepad *gamepad) {
    if (mk8_wii_remote(gamepad, true)) return "Wii Remote + Nunchuk";
    // SDL can reuse a mapping name across different devices of the same model.
    const char *name = SDL_GetJoystickName(SDL_GetGamepadJoystick(gamepad));
    return name && *name ? name : SDL_GetGamepadName(gamepad);
}

static size_t mk8_device_name(const char *name, uint16_t out[81]) {
    size_t used = 0;
    if (!name || !*name) name = mk8_menu_text(mk8_menu_language(),"Unnamed controller","Controle sem nome","Mando sin nombre");
    while (*name && used < 80) {
        Uint32 cp = SDL_StepUTF8(&name, NULL);
        if (cp < 0x10000) out[used++] = (uint16_t)cp;
        else {
            cp -= 0x10000;
            out[used++] = (uint16_t)(0xd800 + (cp >> 10));
            out[used++] = (uint16_t)(0xdc00 + (cp & 1023));
        }
    }
    return used;
}

static size_t mk8_copy_name(uint16_t *out, const uint16_t *name, size_t length, size_t capacity) {
    if (length <= capacity) {
        memcpy(out, name, length * sizeof(*out));
        return length;
    }
    size_t keep = capacity - 1;
    if (keep && name[keep - 1] >= 0xd800 && name[keep - 1] <= 0xdbff) --keep;
    memcpy(out, name, keep * sizeof(*out));
    out[keep++] = 0x2026;
    return keep;
}

static void mk8_controller_label(uint16_t row[80], const char *name) {
    uint16_t label[81];
    size_t n=mk8_device_name(name,label);
    row[mk8_copy_name(row,label,n,79)]=0;
}

static void mk8_label_device(uint16_t row[80], SDL_Gamepad *primary, SDL_Gamepad *partner, bool keyboard) {
    if (!primary) {
        Mk8MenuLanguage lang=mk8_menu_language();
        const char *name=keyboard ? mk8_menu_text(lang,"Keyboard","Teclado","Teclado") :
            mk8_menu_text(lang,"Unassigned","Sem atribuição","Sin asignar");
        mk8_controller_label(row,name);
        return;
    }
    uint16_t left[81], right[81];
    size_t n = mk8_device_name(mk8_attached_name(primary), left);
    if (!partner) {
        mk8_copy_name(row, left, n, 79);
        return;
    }
    size_t m = mk8_device_name(mk8_attached_name(partner), right);
    if (n + 3 + m > 24) {
        mk8_controller_label(row,mk8_menu_text(mk8_menu_language(),"Paired Joy-Cons","Par de Joy-Con","Par de Joy-Con"));
        return;
    }
    memcpy(row, left, n * sizeof(*row));
    memcpy(row + n, u" + ", 3 * sizeof(*row));
    memcpy(row + n + 3, right, m * sizeof(*row));
    row[n + 3 + m] = 0;
}

static void mk8_publish_names(void) {
    uint16_t rows[1 + EXTRA_PADS][80] = {0};
    for (unsigned i = 0; i <= EXTRA_PADS; i++)
        mk8_label_device(rows[i], i ? extra_pad[i - 1] : pad, mk8_partner[i], mk8_assigned_keyboard() == (int)i);
    SDL_LockSpinlock(&mk8_name_lock);
    memcpy(mk8_slot_names, rows, sizeof rows);
    SDL_UnlockSpinlock(&mk8_name_lock);
}

void mk8_controller_names(uint16_t out[4][80]) {
    SDL_LockSpinlock(&mk8_name_lock);
    _Static_assert(sizeof mk8_slot_names >= 4 * sizeof mk8_slot_names[0], "named rows exceed the seats");
    memcpy(out, mk8_slot_names, 4 * sizeof mk8_slot_names[0]);  // the four rows the settings page draws
    SDL_UnlockSpinlock(&mk8_name_lock);
    for (unsigned i = 0; i < 4; i++)
        if (!out[i][0]) mk8_label_device(out[i],NULL,NULL,i==0);
}

static uint64_t mk8_navigation_axes(uint64_t b, int x, int y) {
    if (x < -16000) b |= 1ull << BTN_LEFT;
    if (x > 16000) b |= 1ull << BTN_RIGHT;
    if (y > 16000) b |= 1ull << BTN_UP;
    if (y < -16000) b |= 1ull << BTN_DOWN;
    return b;
}

bool mk8_remote_tilt_held(unsigned seat) {
    if (seat > EXTRA_PADS) return false;
    uint64_t held = seat ? extra_buttons[seat-1] : pad_buttons;
    return ((held | mk8_player_keys(seat).buttons) & (1ull << BIND_Y)) != 0;
}

// SDL publishes the draft owner's buttons only while the assignment popup owns navigation.
static _Atomic uint64_t mk8_draft_navigation = UINT64_MAX;
uint64_t mk8_controller_p1_navigation(void) {
    uint64_t draft = atomic_load(&mk8_draft_navigation);
    if (draft != UINT64_MAX) return draft;
    Mk8KeyState keys = mk8_player_keys(0);
    return mk8_navigation_axes(keys.buttons | pad_buttons,keys.lx + pad_lx,keys.ly + pad_ly);
}

// A held control must be released before a newly uncovered character-select screen sees it.
static _Atomic uint64_t mk8_extra_held[EXTRA_PADS];
static _Atomic unsigned mk8_extra_axes_held[EXTRA_PADS];
void mk8_controller_hold_extra_inputs(void) {
    for (int i=0;i<EXTRA_PADS;i++) {
        Mk8KeyState keys = mk8_player_keys(i+1);
        mk8_extra_held[i]=keys.buttons | extra_buttons[i] | (i==0 ? script2_buttons : 0);
        int32_t axes[]={keys.lx+extra_lx[i]+(i==0 ? script2_lx : 0),keys.ly+extra_ly[i]+(i==0 ? script2_ly : 0),keys.rx+extra_rx[i],keys.ry+extra_ry[i]};
        unsigned mask=0;
        for (unsigned j=0;j<4;j++) if (abs(axes[j])>8000) mask|=1u<<j;
        mk8_extra_axes_held[i]=mask;
    }
}
static void mk8_controller_filter_extra(int i,uint64_t *b,int32_t *lx,int32_t *ly,int32_t *rx,int32_t *ry) {
    if (mk8_extra_held[i]) *b &= ~atomic_fetch_and(&mk8_extra_held[i],*b);
    unsigned mask=mk8_extra_axes_held[i];
    if (!mask) return;
    int32_t *axes[]={lx,ly,rx,ry};
    for (unsigned j=0;j<4;j++) if (mask & (1u<<j)) {
        if (abs(*axes[j])<=8000) atomic_fetch_and(&mk8_extra_axes_held[i],~(1u<<j));
        else *axes[j]=0;
    }
}
