#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "hle.h"
#include "kernel.h"
#include "settings.h"
#include "input_bind.h"
#include "padscript.h"
#include <windows.h>
#undef IN
#undef OUT
#undef LOG
#define LOG(...) ((void)0)
Settings g_settings = { .rumble_intensity = MK8_RUMBLE_MAX };
static unsigned style_notifications;
static KEvent style_event;
pthread_mutex_t g_klock=PTHREAD_MUTEX_INITIALIZER;
void kernel_signal(KObject *event) {
    assert(event==&style_event && pthread_mutex_trylock(&g_klock)==EBUSY);
    ++style_notifications;
}
volatile int g_rt_unwind;
static SDL_AtomicInt core_released;
static char applet_notice[192];
static bool assignment_layout=true;
unsigned mk8_controller_join_players(void);
bool mk8_controller_layout_available(void) { return assignment_layout; }
bool mk8_controller_join_visible(void) { return assignment_layout && mk8_controller_join_players()!=0; }
void kernel_host_wait_begin(void) { SDL_SetAtomicInt(&core_released,1); }
void kernel_host_wait_end(void) { SDL_SetAtomicInt(&core_released,0); }
void menu_notice(const char *text,double seconds) { SDL_strlcpy(applet_notice,text,sizeof applet_notice); }
static char assignment_tip[96];
static unsigned assignment_tips;
void mk8_menu_tip(const char *text) {
    SDL_strlcpy(assignment_tip,text,sizeof assignment_tip);
    ++assignment_tips;
}
static bool host_captures, fixture_f1_capture;
static unsigned fixture_event_limit=~0u;
bool menu_input_captured(void) { return host_captures; }
bool menu_is_open(void) { return false; }
bool mk8_settings_page_active(void) { return false; }
static bool shared_race;
bool mk8_settings_shared_race(void) { return shared_race; }
static bool solo_race;
bool mk8_settings_solo_race(void) { return solo_race; }
static bool one_player;
bool mk8_settings_one_player(void) { return one_player; }
bool game_overlay_captured(void) { return false; }
static bool scripted_input;
bool padscript_active(void) { return scripted_input; }
bool touchpad_handle_event(const SDL_Event *e) { return false; }
bool touch_handle_event(const SDL_Event *e) { return false; }
bool game_pc_key(int sc, bool cmd, bool shift, bool down, bool repeat) { return false; }
bool game_pc_mouse(int button, int act, float x, float y) { return false; }
bool game_pc_wheel(float dx, float dy, bool shift) { return false; }
const char *mk8_switch_first_person(void) { return NULL; }
static bool check_camera_inputs;
static int camera_direction;
bool mk8_camera_menu_move(unsigned seat, int direction, bool captured) {
    (void)seat;
    camera_direction=direction;
    return check_camera_inputs && direction && !captured;
}
void mk8_driver_eye_input(unsigned seat, int32_t *rx, int32_t *ry, bool captured) {
    (void)seat;
    (void)rx;
    (void)ry;
    (void)captured;
}

enum Device { PRO, PAIR_L, PAIR_R, SOLO_L, SOLO_R, DEVICE_COUNT };
static SDL_JoystickID ids[DEVICE_COUNT];
static SDL_JoystickID counted_id;
static unsigned cold_opens, failures_remaining;
static SDL_Gamepad *count_gamepad_open(SDL_JoystickID id) {
    if (id == counted_id && failures_remaining) {
        --failures_remaining;
        return NULL;
    }
    bool cold = id == counted_id && !SDL_GetJoystickFromID(id);
    SDL_Gamepad *g = SDL_OpenGamepad(id);
    if (cold && g) ++cold_opens;
    return g;
}
static bool fixture_serials, returning_serial_ready, spare_serial_ready;
static const char *fixture_serial(SDL_Gamepad *gamepad) {
    if (!fixture_serials) return SDL_GetGamepadSerial(gamepad);
    SDL_JoystickID id = SDL_GetGamepadID(gamepad);
    if (id == ids[PAIR_L]) return "pair-left";
    if (id == ids[PAIR_R]) return returning_serial_ready ? "pair-right" : NULL;
    if (id == ids[SOLO_R]) return spare_serial_ready ? "other-right" : NULL;
    return NULL;
}
// Supply a second, independently failing reader for the virtual Nunchuk.
static int raw_read;
static Uint8 raw_stick[11]={0x32,0,0,128,128,0,0,0,3};
static SDL_hid_device *const raw_handle=(SDL_hid_device *)raw_stick;
static int test_hid_read(SDL_hid_device *handle, unsigned char *data, size_t size, int timeout) {
    assert(handle==raw_handle && size>=sizeof raw_stick && !timeout);
    int count=raw_read;
    if (count>0) memcpy(data,raw_stick,sizeof raw_stick);
    raw_read=0;
    return count;
}
#define SDL_hid_read_timeout test_hid_read
#define SDL_hid_close(h) ((h)==raw_handle ? 0 : SDL_hid_close(h))
#define SDL_hid_open_path(p) (raw_read ? raw_handle : SDL_hid_open_path(p))
#define SDL_GetJoystickPathForID(id) (raw_read ? "fixture" : SDL_GetJoystickPathForID(id))
// SDL virtual joysticks have no serial field.
#define SDL_GetGamepadSerial fixture_serial
#define SDL_OpenGamepad count_gamepad_open
#include "mixed.inc"
static enum Mk8RemoteMode test_remote_mode;
static unsigned test_assists=MK8_TILT;
unsigned mk8_remote_assists(unsigned seat) { return test_assists; }
enum Mk8RemoteMode mk8_remote_mode(void) { return test_remote_mode; }
#undef SDL_hid_read_timeout
#undef SDL_hid_close
#undef SDL_hid_open_path
#undef SDL_GetJoystickPathForID
#undef SDL_OpenGamepad
#undef SDL_GetGamepadSerial
#include "keyboard_routing.inc"

static SDL_Joystick *sticks[DEVICE_COUNT];
static bool buzzing[DEVICE_COUNT];
static bool fixed_navigation;
static bool SDLCALL rumble(void *data, Uint16 low, Uint16 high) {
    *(bool *)data = low || high;
    return true;
}
static bool SDLCALL sensors(void *data, bool enabled) { return true; }
static void attach_as(enum Device device,enum Device model) {
    const char *names[] = {"Contrôle 🎮", "GrIp 左", "GrIp 右", "Nintendo Switch Joy-Con (L)", "Nintendo Switch Joy-Con (R)"};
    const Uint16 products[] = {0x2009, 0x2006, 0x2007, 0x2006, 0x2007};
    SDL_VirtualJoystickSensorDesc motion[] = {{SDL_SENSOR_ACCEL, 200}, {SDL_SENSOR_GYRO, 200}};
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = 0x057e;
    d.product_id = products[model];
    d.name = names[model];
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.sensors = motion;
    d.nsensors = SDL_arraysize(motion);
    d.SetSensorsEnabled = sensors;
    d.userdata = &buzzing[device];
    d.Rumble = rumble;
    ids[device] = SDL_AttachVirtualJoystick(&d);
    assert(ids[device] && SDL_IsJoystickVirtual(ids[device]));
    sticks[device] = SDL_OpenJoystick(ids[device]);
    assert(sticks[device]);
}
static void attach(enum Device device) { attach_as(device,device); }
static void pump(void) {
    mk8_title_pump();
    SDL_UpdateJoysticks();
    SDL_Event event;
    unsigned events=0;
    while (events++<fixture_event_limit && SDL_PollEvent(&event)) {
        extern bool mk8_steam_gamepad_event(const SDL_Event *);
        if (mk8_steam_gamepad_event(&event)) continue;
        mk8_tip_event(&event,fixed_navigation);
        if(mk8_title_event(&event,host_captures)) continue;
        if(fixture_f1_capture && event.type==SDL_EVENT_KEY_DOWN && event.key.scancode==SDL_SCANCODE_F1)
            host_captures=true;
        extern bool settings_test_chord(const SDL_Event *,bool);
        if(settings_test_chord(&event,host_captures) && shared_race) {
            mk8_suppress_settings_buttons(event.gbutton.which,(1u<<SDL_GAMEPAD_BUTTON_BACK)|(1u<<SDL_GAMEPAD_BUTTON_START));
            continue; // The menu consumes the chord's second press.
        }
        input_handle_event(&event);
    }
    mk8_edit_pump();
    mk8_tip_sync();
    mk8_title_after_events();
}
static void set_extra_inputs(bool down) {
    // Guest P2 uses the right Joy-Con upright; its physical A arrives as sideways South.
    assert(SDL_SetJoystickVirtualButton(sticks[PAIR_R], SDL_GAMEPAD_BUTTON_SOUTH, down));
    assert(SDL_SetJoystickVirtualButton(sticks[SOLO_L], SDL_GAMEPAD_BUTTON_EAST, down));
    assert(SDL_SetJoystickVirtualButton(sticks[SOLO_R], SDL_GAMEPAD_BUTTON_DPAD_LEFT, down));
    assert(SDL_SetJoystickVirtualAxis(sticks[PAIR_R], SDL_GAMEPAD_AXIS_LEFTY, down ? 24000 : 0));
    assert(SDL_SetJoystickVirtualAxis(sticks[SOLO_L], SDL_GAMEPAD_AXIS_LEFTX, down ? -20000 : 0));
    assert(SDL_SetJoystickVirtualAxis(sticks[SOLO_R], SDL_GAMEPAD_AXIS_LEFTY, down ? 32000 : 0));
    pump();
}
static void check_extra_inputs(bool physically_held, bool visible) {
    const int32_t expected[EXTRA_PADS][4]={{0,0,24000,0},{-20000,0,0,0},{0,-32000,0,0}};
    const uint64_t buttons[EXTRA_PADS]={1ull<<BIND_A,1ull<<BIND_A,1ull<<BIND_LEFT};
    for(int i=0;i<EXTRA_PADS;i++) {
        uint64_t b=extra_buttons[i];
        int32_t axes[]={extra_lx[i],extra_ly[i],extra_rx[i],extra_ry[i]};
        assert(b==(physically_held ? buttons[i] : 0));
        for(int j=0;j<4;j++) assert(axes[j]==(physically_held ? expected[i][j] : 0));
        mk8_controller_filter_extra(i,&b,&axes[0],&axes[1],&axes[2],&axes[3]);
        assert(b==(visible ? buttons[i] : 0));
        for(int j=0;j<4;j++) assert(axes[j]==(visible ? expected[i][j] : 0));
    }
}
static void check_popup_owner(void) {
    const uint64_t plus = 1ull << BTN_PLUS;
    assert(SDL_SetJoystickVirtualButton(sticks[PAIR_R], SDL_GAMEPAD_BUTTON_START, true));
    pump();
    assert((extra_buttons[0] & plus) && !mk8_controller_p1_navigation());
    assert(SDL_SetJoystickVirtualButton(sticks[PRO], SDL_GAMEPAD_BUTTON_START, true));
    pump();
    assert(mk8_controller_p1_navigation() == plus);
    assert(SDL_SetJoystickVirtualButton(sticks[PAIR_R], SDL_GAMEPAD_BUTTON_START, false));
    assert(SDL_SetJoystickVirtualButton(sticks[PRO], SDL_GAMEPAD_BUTTON_START, false));
    pump();
    assert(!(extra_buttons[0] & plus) && !mk8_controller_p1_navigation());
    SDL_Event key = {.type = SDL_EVENT_KEY_DOWN};
    key.key.scancode = SDL_SCANCODE_RETURN;
    input_handle_event(&key);
    assert(mk8_controller_p1_navigation() == plus);
    key.type = SDL_EVENT_KEY_UP;
    input_handle_event(&key);
    assert(!mk8_controller_p1_navigation());
    set_extra_inputs(true);
    assert(extra_buttons[0] && extra_buttons[1] && extra_buttons[2]);
    assert(!mk8_controller_p1_navigation());
    assert(SDL_SetJoystickVirtualButton(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, true));
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTX, 32000));
    pump();
    assert(mk8_controller_p1_navigation() == ((1u << BIND_A) | (1u << BIND_RIGHT)));
    assert(SDL_SetJoystickVirtualButton(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, false));
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTX, 0));
    pump();
    assert(!mk8_controller_p1_navigation());
    mk8_controller_hold_extra_inputs();
    check_extra_inputs(true,false);
    check_extra_inputs(true,false);
    set_extra_inputs(false);
    check_extra_inputs(false,false);
    set_extra_inputs(true);
    check_extra_inputs(true,true);
    set_extra_inputs(false);
}
static void check_popup_names(void) {
    uint16_t rows[4][80];
    mk8_controller_names(rows);
    assert(!memcmp(rows[0], u"Contrôle 🎮", sizeof(u"Contrôle 🎮")));
    assert(!memcmp(rows[1], u"GrIp 左 + GrIp 右", sizeof(u"GrIp 左 + GrIp 右")));
    assert(!memcmp(rows[2], u"Nintendo Switch Joy-Con (L)", sizeof(u"Nintendo Switch Joy-Con (L)")));
    assert(!memcmp(rows[3], u"Nintendo Switch Joy-Con (R)", sizeof(u"Nintendo Switch Joy-Con (R)")));
    mk8_label_device(rows[2], extra_pad[1], extra_pad[2], false);
    assert(!memcmp(rows[2], u"Paired Joy-Cons", sizeof(u"Paired Joy-Cons")));
    uint16_t scratch[81], limited[80] = {0};
    assert(mk8_device_name(NULL, scratch) == 18);
    assert(!memcmp(scratch, u"Unnamed controller", 18 * sizeof(uint16_t)));
    char longname[100];
    memset(longname, 'A', 77);
    strcpy(longname + 77, "🎮🎮🎮🎮");
    size_t n = mk8_device_name(longname, scratch);
    assert(mk8_copy_name(limited, scratch, n, 79) == 78);
    assert(limited[76] == 'A' && limited[77] == 0x2026 && !limited[78]);
}
static void pulse(unsigned player, unsigned side, float amplitude) {
    struct { uint32_t handle; Mk8Vibration value; } payload = {
        3u | (player << 8) | (side << 16), {amplitude, 160, amplitude, 320}
    };
    IpcReq req = {.cmd=201, .data=(const uint8_t *)&payload, .data_size=sizeof payload};
    IpcResp resp = {0};
    mk8_hid_rumble(&req, &resp);
    mk8_rumble_pump();
    assert(!resp.result);
}
static void expect_buzz(enum Device device) {
    for (int i = 0; i < DEVICE_COUNT; ++i) assert(buzzing[i] == (i == device));
}
static void check_pulse(unsigned player, unsigned side, enum Device device) {
    pulse(player, side, 1.f);
    expect_buzz(device);
    pulse(player, side, 0.f);
    expect_buzz(DEVICE_COUNT);
}
static void check_batched_pair(void) {
    uint8_t *guest = VirtualAlloc((void *)(GUEST_LO + 0x100000), 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(guest);
    uint32_t handles[] = {3u | 1u << 8, 3u | 1u << 8 | 1u << 16};
    Mk8Vibration values[] = {{.25f, 120, .5f, 220}, {.5f, 240, .75f, 440}};
    memcpy(guest, handles, sizeof handles);
    memcpy(guest + 16, values, sizeof values);
    IpcReq batch = {.cmd=206, .nx=2};
    batch.x[0] = (IpcBuf){(uintptr_t)guest, sizeof handles};
    batch.x[1] = (IpcBuf){(uintptr_t)(guest + 16), sizeof values};
    IpcResp resp = {0};
    mk8_hid_rumble(&batch, &resp);
    mk8_rumble_pump();
    assert(!resp.result && buzzing[PAIR_L] && buzzing[PAIR_R]);
    assert(!buzzing[PRO] && !buzzing[SOLO_L] && !buzzing[SOLO_R]);
    for (unsigned side = 0; side < 2; ++side) {
        IpcReq get = {.cmd=202, .data=(const uint8_t *)&handles[side], .data_size=sizeof(uint32_t)};
        IpcResp state = {0};
        mk8_hid_rumble(&get, &state);
        assert(!state.result && !memcmp(state.data, values + side, sizeof values[0]));
        pulse(1, side, 0.f);
        if (!side) expect_buzz(PAIR_R);
    }
    expect_buzz(DEVICE_COUNT);
    assert(VirtualFree(guest, 0, MEM_RELEASE));
}
static void check_motion(unsigned player, enum Device source, bool upright_pair) {
    const float value[] = {source + 1.f, 10.f, 12.f};
    const uint64_t ns = SDL_GetTicksNS();
    assert(SDL_SendJoystickVirtualSensorData(sticks[source], SDL_SENSOR_ACCEL, ns, value, 3));
    assert(SDL_SendJoystickVirtualSensorData(sticks[source], SDL_SENSOR_GYRO, ns, value, 3));
    pump();
    float accel[3], gyro[3];
    uint64_t generation, stamp;
    assert(mk8_motion_read(player, &generation, &stamp, accel, gyro) && stamp == ns);
    assert(accel[0] == (upright_pair ? value[2] : value[0]));
    assert(accel[1] == value[1] && accel[2] == (upright_pair ? -value[0] : value[2]));
    assert(!memcmp(accel, gyro, sizeof accel));
}

static enum Mk8EditState edit(enum Mk8EditCommand cmd, int row, int other) {
    assert(mk8_edit_command(cmd,row,other));
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_PENDING);
    mk8_edit_pump();
    return mk8_edit_view(NULL,0,NULL);
}

static void button(SDL_Joystick *j, SDL_GamepadButton button, bool pressed) {
    assert(SDL_SetJoystickVirtualButton(j,button,pressed));
    pump();
}

static uint64_t guest_buttons(unsigned player) {
    Cpu cpu={0};
    uint64_t state[5];
    fill_state(&cpu,(uint8_t *)state,player,false);
    return state[1];
}

static void shoulders(SDL_Joystick *j);

static void check_keyboard_splitter(void) {
    attach(PRO);
    attach_as(PAIR_L, PRO);
    pump();
    SDL_JoystickID slots[1 + EXTRA_PADS][2] = {{ids[PAIR_L]}, {ids[PRO]}};
    assert(mk8_assign_layout(slots, 0, false));

    // A splitter can deliver one press as both a native key and a P2 gamepad button.
    SDL_Event key = {.type = SDL_EVENT_KEY_DOWN};
    key.key.scancode = SDL_SCANCODE_K;
    input_handle_event(&key);
    button(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, true);
    assert((guest_buttons(0) & (1ull << BIND_A)) && (guest_buttons(1) & (1ull << BIND_A)));
    button(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, false);
    key.type = SDL_EVENT_KEY_UP;
    input_handle_event(&key);

    // Clear all removes the native keyboard assignment before enrolling the two gamepads.
    assert(edit(MK8_EDIT_BEGIN, 2, 0) == MK8_EDIT_READY);
    assert(edit(MK8_EDIT_CLEAR_ALL, 0, 0) == MK8_EDIT_LISTEN);
    shoulders(sticks[PAIR_L]);
    shoulders(sticks[PRO]);
    assert(edit(MK8_EDIT_APPLY, 0, 0) == MK8_EDIT_APPLIED);
    assert(mk8_assigned_keyboard() == -1);

    key.type = SDL_EVENT_KEY_DOWN;
    input_handle_event(&key);
    button(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, true);
    assert(!(guest_buttons(0) & (1ull << BIND_A)) && (guest_buttons(1) & (1ull << BIND_A)));
    button(sticks[PRO], SDL_GAMEPAD_BUTTON_EAST, false);
    button(sticks[PAIR_L], SDL_GAMEPAD_BUTTON_EAST, true);
    assert((guest_buttons(0) & (1ull << BIND_A)) && !(guest_buttons(1) & (1ull << BIND_A)));
    button(sticks[PAIR_L], SDL_GAMEPAD_BUTTON_EAST, false);
    key.type = SDL_EVENT_KEY_UP;
    input_handle_event(&key);
}

static void expect_sticks(unsigned player, int32_t lx, int32_t ly, int32_t rx, int32_t ry) {
    Cpu cpu = {0};
    uint64_t state[5];
    int32_t expected[] = {lx, ly, rx, ry};
    fill_state(&cpu, (uint8_t *)state, player, false);
    assert(!memcmp(expected, &state[2], sizeof expected));
}

static void check_stick_deadzone(void) {
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTX, 3900));
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTY, 4200));
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_RIGHTX, -32768));
    assert(SDL_SetJoystickVirtualAxis(sticks[PAIR_L], SDL_GAMEPAD_AXIS_LEFTX, 6000));
    assert(SDL_SetJoystickVirtualAxis(sticks[PAIR_L], SDL_GAMEPAD_AXIS_LEFTY, -6000));
    assert(SDL_SetJoystickVirtualAxis(sticks[PAIR_R], SDL_GAMEPAD_AXIS_LEFTX, -32768));
    button(sticks[PRO], SDL_GAMEPAD_BUTTON_SOUTH, true);
    uint64_t buttons = guest_buttons(0);
    assert(buttons & (1u << BIND_B));
    expect_sticks(0, 3900, -4200, -32767, 0);
    expect_sticks(1, 6000, -6000, 0, -32767);

    // The setting affects the next HID read even while the physical axes stay still.
    mk8_set_stick_deadzone(20);
    expect_sticks(0, 0, 0, -32767, 0);
    expect_sticks(1, 1708, -1708, 0, -32767);
    assert(guest_buttons(0) == buttons);
    script_lx = 4000;
    expect_sticks(0, 4000, 0, -32767, 0);
    script_lx = 0;

    mk8_set_stick_deadzone(50);
    expect_sticks(1, 0, 0, 0, -32767);
    mk8_set_stick_deadzone(0);
    expect_sticks(1, 6000, -6000, 0, -32767);
    // A 2% rightward drift on an active stick is filtered by a 5% dead zone (#238).
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTX, 655));
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTY, 0));
    pump();
    expect_sticks(0, 655, 0, -32767, 0);
    mk8_set_stick_deadzone(5);
    expect_sticks(0, 0, 0, -32767, 0);
}

static void check_blocked_settings_chord(void) {
    const uint64_t plus = 1ull << BTN_PLUS, minus = 1ull << BTN_MINUS;
    Cpu cpu = {0};
    uint64_t p1[5], p2[5];
    shared_race=true;
    for(unsigned order=0;order<2;order++) {
        SDL_GamepadButton first=order ? SDL_GAMEPAD_BUTTON_START : SDL_GAMEPAD_BUTTON_BACK;
        SDL_GamepadButton second=order ? SDL_GAMEPAD_BUTTON_BACK : SDL_GAMEPAD_BUTTON_START;
        button(sticks[PRO],first,true);
        assert(!(guest_buttons(0)&(plus|minus)));
        button(sticks[PRO],second,true);
        button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_SOUTH,true);
        assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFTX,21000));
        pump();
        fill_state(&cpu,(uint8_t *)p1,0,false);
        fill_state(&cpu,(uint8_t *)p2,1,false);
        assert(!(p1[1]&(plus|minus)) && (int32_t)p1[2]==21000);
        assert(p2[1]&(1ull<<BIND_A));
        button(sticks[PRO],first,false);
        assert(!(guest_buttons(0)&(plus|minus)));
        button(sticks[PRO],second,false);
        assert(!(guest_buttons(0)&(plus|minus)));
        button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_SOUTH,false);
    }
    // Both physical events can arrive between game reads. Preserve a single, released guest tap.
    const SDL_GamepadButton physical[]={SDL_GAMEPAD_BUTTON_BACK,SDL_GAMEPAD_BUTTON_START};
    const uint64_t mapped[]={minus,plus};
    for(unsigned i=0;i<2;i++) {
        assert(SDL_SetJoystickVirtualButton(sticks[PRO],physical[i],true)); SDL_UpdateJoysticks();
        assert(SDL_SetJoystickVirtualButton(sticks[PRO],physical[i],false)); pump();
        assert(!(guest_buttons(1)&(plus|minus)));
        assert((guest_buttons(0)&(plus|minus))==mapped[i]);
        assert((guest_buttons(0)&(plus|minus))==mapped[i]); // MK8 polls repeatedly within a frame.
        ++presented_frames; assert((guest_buttons(0)&(plus|minus))==mapped[i]);
        ++presented_frames;
        assert(!(guest_buttons(0)&(plus|minus)));
    }
    // P2's two physical grips have independent stock Minus/Plus buttons.
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_BACK,true);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_START,true);
    assert(!(guest_buttons(0)&(plus|minus)) && (guest_buttons(1)&(plus|minus))==plus);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_START,true);
    assert((guest_buttons(1)&(plus|minus))==(plus|minus));
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_START,false);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_START,false);
    assert(!(guest_buttons(1)&(plus|minus)));
    // P4's standalone tap cannot complete P1's shortcut or deliver a pulse to the wrong seat.
    button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_START,true);
    assert(!(guest_buttons(0)&(plus|minus)) && !(guest_buttons(3)&(plus|minus)));
    button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_START,false);
    assert((guest_buttons(3)&(plus|minus))==plus);
    presented_frames+=2;
    assert(!(guest_buttons(3)&(plus|minus)));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_BACK,false);
    assert((guest_buttons(0)&(plus|minus))==minus);
    presented_frames+=2;
    assert(!(guest_buttons(0)&(plus|minus)));
    // A non-pause action bound to Back must still act like a held button.
    int normal_a=g_bind_pad[BIND_A];
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_BACK;
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_BACK,true);
    assert((guest_buttons(0)&((1ull<<BIND_A)|minus))==(1ull<<BIND_A));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_BACK,false);
    assert((guest_buttons(0)&((1ull<<BIND_A)|minus))==minus);
    presented_frames+=2; assert(!(guest_buttons(0)&minus));
    g_bind_pad[BIND_A]=normal_a;
    // Host UI may take or release focus while the physical Start button is held.
    for(unsigned captured_on_down=0;captured_on_down<2;captured_on_down++) {
        host_captures=captured_on_down; button(sticks[PRO],SDL_GAMEPAD_BUTTON_START,true);
        host_captures=!captured_on_down; button(sticks[PRO],SDL_GAMEPAD_BUTTON_START,false);
        host_captures=false; assert(!(guest_buttons(0)&(plus|minus)));
    }
    // Only Start/Back need to wait. A different physical button bound to Pause is immediate.
    int normal_plus=g_bind_pad[BIND_PLUS]; g_bind_pad[BIND_PLUS]=SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    assert(guest_buttons(0)&plus);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
    assert(!(guest_buttons(0)&plus)); g_bind_pad[BIND_PLUS]=normal_plus;
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO], SDL_GAMEPAD_AXIS_LEFTX, 0));
    pump();
    shared_race=false;
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_START,true); assert(guest_buttons(0)&plus);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_START,false); assert(!(guest_buttons(0)&plus));
}

static void shoulders(SDL_Joystick *j) {
    button(j,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
    button(j,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    button(j,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
    button(j,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
}

static void check_tips(SDL_Joystick *generic, SDL_JoystickID spare) {
    struct Mk8ControlTips tips;
    mk8_control_tips(false,&tips);
    assert(tips.source==MK8_TIP_NINTENDO && !strcmp(tips.label[MK8_TIP_CONFIRM],"A"));
    SDL_Event key={0};
    key.type=SDL_EVENT_KEY_DOWN; key.key.scancode=SDL_SCANCODE_L;
    mk8_tip_event(&key,false); mk8_tip_sync(); mk8_control_tips(false,&tips);
    assert(tips.source==MK8_TIP_KEYBOARD && !strcmp(tips.label[MK8_TIP_CONFIRM],"K"));
    g_bind_key[BIND_A]=SDL_SCANCODE_TAB;
    mk8_tip_sync(); mk8_control_tips(false,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"Tab"));
    mk8_control_tips(true,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"Enter"));
    g_bind_pad[BIND_A]=PADB_LTRIGGER; mk8_tip_sync();
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFT_TRIGGER,32767)); pump();
    mk8_control_tips(false,&tips);
    assert((mk8_controller_p1_navigation()&1) && tips.source==MK8_TIP_NINTENDO && !strcmp(tips.label[MK8_TIP_CONFIRM],"ZL"));
    mk8_tip_event(&key,false); mk8_tip_sync();
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFT_TRIGGER,29000)); pump();
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_KEYBOARD); // Held trigger is not a new input.
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFT_TRIGGER,-32768)); pump();
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_EAST;
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_EAST,true); button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_EAST,false);
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_KEYBOARD); // P2 has no ownership here.
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,true); button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,false);
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_WEST;
    mk8_tip_sync(); mk8_control_tips(false,&tips);
    assert(tips.source==MK8_TIP_NINTENDO && !strcmp(tips.label[MK8_TIP_CONFIRM],"Y"));
    mk8_control_tips(true,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"A"));
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_SOUTH; g_bind_pad[BIND_B]=SDL_GAMEPAD_BUTTON_EAST;
    mk8_tip_sync(); mk8_control_tips(true,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"B"));
    fixed_navigation=true;
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_EAST,true); button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_EAST,false);
    mk8_control_tips(true,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"B")); // P2 fallback doesn't own P1's hints.
    mk8_control_tips(false,&tips); assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"B")); // Still the P1 Pro.
    fixed_navigation=false;
    g_bind_key[BIND_A]=SDL_SCANCODE_K; g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_EAST; g_bind_pad[BIND_B]=SDL_GAMEPAD_BUTTON_SOUTH;
    SDL_JoystickID layout[1 + EXTRA_PADS][2]={{spare,0},{ids[PRO],0},{ids[PAIR_L],ids[PAIR_R]},{ids[SOLO_L],0}};
    assert(mk8_assign_layout(layout,1,false)); mk8_tip_sync();
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_GENERIC && !strcmp(tips.label[MK8_TIP_CONFIRM],"East"));
    mk8_tip_icon_choice(PROMPTS_XBOX);
    mk8_tip_sync(); mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_XBOX && !strcmp(tips.label[MK8_TIP_CONFIRM],"B"));
    mk8_tip_icon_choice(PROMPTS_PLAYSTATION);
    mk8_tip_sync(); mk8_control_tips(true,&tips); assert(tips.source==MK8_TIP_PLAYSTATION && !strcmp(tips.label[MK8_TIP_CONFIRM],"Circle"));
    mk8_tip_icon_choice(PROMPTS_AUTO);
    mk8_tip_event(&key,false); mk8_tip_sync(); mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_GENERIC);
    // SDL virtual remapping changes a device's published label family without changing its attachment ID.
    const SDL_GamepadType types[]={SDL_GAMEPAD_TYPE_XBOXONE,SDL_GAMEPAD_TYPE_PS5};
    const char *names[]={"B","Circle"};
    char *original=SDL_GetGamepadMappingForID(spare); assert(original);
    for (int i=0;i<2;i++) {
        char mapping[256],guid[33];
        SDL_GUIDToString(SDL_GetJoystickGUIDForID(spare),guid,sizeof guid);
        snprintf(mapping,sizeof mapping,"%s,Family test,a:b0,b:b1,x:b2,y:b3,type:%s,",guid,SDL_GetGamepadStringForType(types[i]));
        assert(SDL_SetGamepadMapping(spare,mapping)); pump();
        button(generic,SDL_GAMEPAD_BUTTON_EAST,true); button(generic,SDL_GAMEPAD_BUTTON_EAST,false);
        mk8_control_tips(false,&tips);
        assert(tips.source==(i ? MK8_TIP_PLAYSTATION : MK8_TIP_XBOX) && !strcmp(tips.label[MK8_TIP_CONFIRM],names[i]));
        assert(!strcmp(mk8_prompt_label(0,NULL),names[i]));
        g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_SOUTH; mk8_tip_sync();
        assert(!strcmp(mk8_prompt_label(0,NULL),i ? "Cross" : "A"));
        g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_EAST; mk8_tip_sync();
    }
    assert(SDL_SetGamepadMapping(spare,original)); SDL_free(original); pump();
    key.key.scancode=SDL_SCANCODE_F1; mk8_tip_event(&key,false); mk8_tip_sync();
    mk8_control_tips(true,&tips); assert(tips.source==MK8_TIP_GENERIC);
    layout[0][0]=0;
    assert(mk8_assign_layout(layout,1,false)); mk8_tip_sync();
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_NONE && !*tips.label[MK8_TIP_BACK]);
    mk8_control_tips(true,&tips); assert(tips.source==MK8_TIP_KEYBOARD && !strcmp(tips.label[MK8_TIP_BACK],"Esc"));
    assert(mk8_assign_layout(layout,0,false)); mk8_tip_sync();
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_KEYBOARD);
    mk8_tip_icon_choice(PROMPTS_XBOX);
    mk8_tip_sync(); mk8_control_tips(true,&tips); assert(tips.source==MK8_TIP_KEYBOARD && !strcmp(tips.label[MK8_TIP_CONFIRM],"Enter"));
    assert(!strcmp(mk8_prompt_label(0,NULL),bind_pad_label(g_bind_pad[BIND_A],1)));
    uint32_t revision=texpatch_generation();
    mk8_tip_sync(); assert(revision==texpatch_generation());
    mk8_tip_icon_choice(PROMPTS_PLAYSTATION); mk8_tip_sync();
    assert(revision!=texpatch_generation() && !strcmp(mk8_prompt_label(6,NULL),"L2"));
    mk8_tip_icon_choice(PROMPTS_XBOX);
    layout[0][0]=ids[SOLO_R];
    assert(mk8_assign_layout(layout,1,false)); mk8_tip_sync();
    assert(!mk8_prompt_label(0,NULL));
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_NINTENDO && !strcmp(tips.label[MK8_TIP_CONFIRM],"X"));
    assert(!*tips.label[MK8_TIP_CLEAR_ALL] && !strcmp(tips.label[MK8_TIP_PLUS],"Plus"));
    mk8_control_tips(true,&tips); assert(!strcmp(tips.label[MK8_TIP_DOWN],"Stick down"));
    layout[0][0]=ids[PAIR_L]; layout[2][0]=layout[2][1]=0;
    assert(mk8_assign_layout(layout,1,false)); mk8_tip_sync();
    mk8_control_tips(false,&tips); assert(!*tips.label[MK8_TIP_CLEAR_ALL] && !strcmp(tips.label[MK8_TIP_PLUS],"Minus"));
    g_bind_pad[BIND_MINUS]=SDL_GAMEPAD_BUTTON_LEFT_PADDLE2; mk8_tip_sync(); mk8_control_tips(false,&tips);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,true);
    assert((mk8_controller_p1_navigation()&(1ull<<BIND_MINUS)) && !strcmp(tips.label[MK8_TIP_CLEAR_ALL],"ZL"));
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,false); g_bind_pad[BIND_MINUS]=SDL_GAMEPAD_BUTTON_BACK;
    mk8_tip_icon_choice(PROMPTS_AUTO);
    layout[0][1]=ids[PAIR_R];
    assert(mk8_assign_layout(layout,1,false)); mk8_tip_sync();
    mk8_control_tips(false,&tips); assert(!strcmp(tips.label[MK8_TIP_CLEAR_ALL],"Minus"));
    fixed_navigation=true;
    for(int side=0;side<2;side++) {
        SDL_Joystick *stick=sticks[side ? PAIR_R : PAIR_L];
        assert(SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_LEFTY,26000)); pump();
        mk8_control_tips(true,&tips);
        assert(!strcmp(tips.label[MK8_TIP_DOWN],side ? "R stick right" : "L stick left"));
        // F1 samples raw +Y (down). In the upright pair this is physical left on L or physical right on R.
        assert((side ? pad_rx : pad_lx)==(side ? 26000 : -26000));
        button(stick,SDL_GAMEPAD_BUTTON_EAST,true);
        assert(SDL_GetGamepadButton(SDL_GetGamepadFromID(SDL_GetJoystickID(stick)),SDL_GAMEPAD_BUTTON_EAST));
        assert(!strcmp(tips.label[MK8_TIP_CONFIRM],side ? "X" : "Down"));
        button(stick,SDL_GAMEPAD_BUTTON_EAST,false);
        assert(SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_LEFTY,0)); pump();
    }
    fixed_navigation=false;
    assert(mk8_assign_gamepads(NULL)); mk8_tip_sync();
}

static void check_pair_split(void) {
    SDL_JoystickID layout[1 + EXTRA_PADS][2]={{ids[PAIR_L],ids[PAIR_R]},{ids[PRO]}};
    for (int trial=0; trial<3; ++trial) {
        enum Device moved=trial==2 ? PAIR_R : PAIR_L, kept=moved==PAIR_L ? PAIR_R : PAIR_L;
        int keyboard=trial==2 ? 0 : -1;
        assert(mk8_assign_layout(layout,keyboard,false));
        assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
        assert(mk8_edit_has_pair());
        assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
        shoulders(sticks[moved]);
        assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY);
        assert(mk8_editor.slots[0][0]==ids[kept] && !mk8_editor.slots[0][1]);
        assert(mk8_editor.slots[1][0]==ids[moved] && !mk8_editor.slots[1][1]);
        assert(!mk8_edit_has_pair());
        assert(SDL_GetGamepadID(pad)==ids[PAIR_L] && mk8_partner[0] && SDL_GetGamepadID(extra_pad[0])==ids[PRO]);
        button(sticks[moved],SDL_GAMEPAD_BUTTON_EAST,true);
        assert(!(mk8_controller_p1_navigation()&(1ull<<BIND_A)));
        button(sticks[moved],SDL_GAMEPAD_BUTTON_EAST,false);
        SDL_Event key={.type=SDL_EVENT_KEY_DOWN};
        key.key.scancode=SDL_SCANCODE_K;
        input_handle_event(&key); mk8_tip_sync();
        assert(!!(mk8_controller_p1_navigation()&(1ull<<BIND_A))==(keyboard==0));
        key.type=SDL_EVENT_KEY_UP; input_handle_event(&key); mk8_tip_sync();
        button(sticks[kept],SDL_GAMEPAD_BUTTON_EAST,true);
        assert(mk8_controller_p1_navigation()&(1ull<<BIND_A));
        button(sticks[kept],SDL_GAMEPAD_BUTTON_EAST,false);
        if (trial==0) {
            assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
            assert(SDL_GetGamepadID(mk8_partner[0])==ids[PAIR_R] && SDL_GetGamepadID(extra_pad[0])==ids[PRO]);
            continue;
        }
        assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
        assert(mk8_assigned_keyboard()==keyboard);
        for (int player=0; player<2; ++player) {
            SDL_Joystick *grip=sticks[player ? moved : kept];
            button(grip,SDL_GAMEPAD_BUTTON_EAST,true);
            assert(guest_buttons(player)==(1ull<<BIND_A) && !guest_buttons(1-player));
            button(grip,SDL_GAMEPAD_BUTTON_EAST,false);
        }
    }
    // A player can also register one half on their own row and give away the other.
    assert(mk8_assign_layout(layout,-1,false));
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,0,0)==MK8_EDIT_LISTEN);
    shoulders(sticks[PAIR_R]);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    shoulders(sticks[PAIR_L]);
    assert(edit(MK8_EDIT_CLEAR,1,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,0,0)==MK8_EDIT_LISTEN);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,true);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,false);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    assert(edit(MK8_EDIT_KEYBOARD,1,0)==MK8_EDIT_READY);
    assert(mk8_edit_has_pair());
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(SDL_GetGamepadID(pad)==ids[PAIR_L] && SDL_GetGamepadID(mk8_partner[0])==ids[PAIR_R] && mk8_assigned_keyboard()==1);
    assert(mk8_assign_gamepads(NULL));
}

static void check_spare_seats(void) {
    SDL_JoystickID layout[1 + EXTRA_PADS][2]={{ids[PAIR_L],ids[PAIR_R]},{0},{ids[PRO]},{ids[SOLO_L],ids[SOLO_R]}};
    assert(mk8_assign_layout(layout,1,false));
    for (int apply=0; apply<2; ++apply) {
        assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
        assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
        shoulders(sticks[PRO]);
        assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY);
        assert(!extra_pad[0] && extra_pad[1]==SDL_GetGamepadFromID(ids[PRO]) && mk8_assigned_keyboard()==1);
        if (!apply) assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
        else assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    }
    assert(pad==SDL_GetGamepadFromID(ids[PAIR_L]) && mk8_partner[0]==SDL_GetGamepadFromID(ids[PAIR_R]));
    assert(mk8_pair_side(pad,"mk8.pair.right")==mk8_partner[0]);
    assert(mk8_pair_side(mk8_partner[0],"mk8.pair.left")==pad);
    assert(extra_pad[0]==SDL_GetGamepadFromID(ids[PRO]) && !extra_pad[1] && mk8_assigned_keyboard()==-1);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    shoulders(sticks[SOLO_L]);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(extra_pad[0]==SDL_GetGamepadFromID(ids[SOLO_L]));
    assert(extra_pad[2]==SDL_GetGamepadFromID(ids[SOLO_R]) && !mk8_partner[3]);
    assert(!mk8_pair_side(extra_pad[0],"mk8.pair.right") && !mk8_pair_side(extra_pad[2],"mk8.pair.left"));
    // Re-form the pair from one active and one spare grip.
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    button(sticks[SOLO_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,true);
    button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
    button(sticks[SOLO_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,false);
    button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(extra_pad[0]==SDL_GetGamepadFromID(ids[SOLO_L]) && mk8_partner[1]==SDL_GetGamepadFromID(ids[SOLO_R]));
    assert(!extra_pad[2]);
    assert(mk8_assign_gamepads(NULL));
}

static void check_live_editor(void) {
    const SDL_JoystickID old_p4=SDL_GetGamepadID(extra_pad[2]);
    assert(!mk8_explicit_slots && mk8_assigned_keyboard()==0);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED && !mk8_explicit_slots);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_SWAP,0,1)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(mk8_assigned_keyboard()==0 && SDL_GetGamepadID(pad)==ids[PAIR_L]);
    assert(mk8_assign_gamepads(NULL));
    // Keep this device unassigned until the editor opens it, even with spare seats.
    SDL_JoystickID assigned[1 + EXTRA_PADS][2] = {0};
    for (unsigned seat = 0; seat <= EXTRA_PADS; ++seat) {
        assigned[seat][0] = SDL_GetGamepadID(*mk8_primary_slot(seat));
        assigned[seat][1] = SDL_GetGamepadID(mk8_partner[seat]);
    }
    assert(mk8_assign_gamepads(assigned));
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type=SDL_JOYSTICK_TYPE_GAMEPAD; d.vendor_id=0x1209; d.product_id=1; d.name="Spare USB pad";
    d.naxes=SDL_GAMEPAD_AXIS_COUNT; d.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    SDL_JoystickID spare=SDL_AttachVirtualJoystick(&d);
    SDL_Joystick *usb=SDL_OpenJoystick(spare); assert(usb); pump();
    assert(!SDL_GetGamepadFromID(spare));
    check_tips(usb,spare);
    assert(mk8_assign_gamepads(assigned));
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(SDL_GetGamepadFromID(spare));
    assert(edit(MK8_EDIT_CLEAR,1,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_FAILED);
    assert(SDL_GetGamepadID(extra_pad[0])==ids[PAIR_L]);
    button(usb,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    button(usb,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_LISTEN);
    button(usb,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
    button(usb,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
    unsigned tips_before=assignment_tips;
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
    assert(assignment_tips==tips_before); // One shoulder isn't a join request.
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    assert(assignment_tips==tips_before+1 && !strcmp(assignment_tip,"This controller is already assigned to Player 1."));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
    assert(assignment_tips==tips_before+1); // The same chord is still held.
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_LISTEN);
    shoulders(usb);
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY);
    assert(SDL_GetGamepadID(extra_pad[0])==ids[PAIR_L]);
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
    assert(!SDL_GetGamepadFromID(spare) && SDL_GetGamepadID(extra_pad[2])==old_p4);

    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,0,0)==MK8_EDIT_LISTEN);
    shoulders(usb);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED && SDL_GetGamepadID(pad)==spare);
    assert(mk8_assigned_keyboard()==-1);
    assert(mk8_assign_gamepads(NULL));
    assert(edit(MK8_EDIT_BEGIN,4,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_CLEAR_ALL,0,0)==MK8_EDIT_LISTEN);
    shoulders(usb); // First to join takes P1, regardless of USB/SDL enumeration order.
    int row=-1;
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==1);
    // An interleaved second player must not complete another player's mixed pair.
    for (int reverse=0; reverse<2; reverse++) {
        enum Device devices[4]={PAIR_L,SOLO_R,SOLO_L,PAIR_R};
        for (int i=0;i<4;i++) {
            enum Device dev=devices[reverse ? 3-i : i];
            button(sticks[dev],dev==PAIR_L || dev==SOLO_L ? SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 : SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
        }
        assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_AMBIGUOUS && row==1);
        for (int i=0;i<4;i++)
            button(sticks[devices[i]],i%2==0 ? SDL_GAMEPAD_BUTTON_LEFT_PADDLE1 : SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    }
    // A released first grip cannot pair with a much later press on another person's grip.
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_NEED_LEFT && row==1);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==1);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,true);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_NEED_RIGHT && row==1);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_PAIR_HELD && row==1);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,false);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==2);
    shoulders(sticks[SOLO_R]);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==3);
    shoulders(sticks[SOLO_L]);
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY);
    assert(SDL_GetGamepadID(pad)==ids[PRO]);
    struct Mk8ControlTips tips;
    mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_GENERIC && !strcmp(tips.label[MK8_TIP_CONFIRM],"East"));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,true);
    assert(!(mk8_controller_p1_navigation()&1));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,false);
    button(usb,SDL_GAMEPAD_BUTTON_EAST,true);
    assert(mk8_controller_p1_navigation()&1);
    button(usb,SDL_GAMEPAD_BUTTON_EAST,false);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(SDL_GetGamepadID(pad)==spare && mk8_assigned_keyboard()==-1);
    mk8_tip_sync(); mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_GENERIC);
    assert(SDL_GetGamepadID(extra_pad[0])==ids[PAIR_L] && SDL_GetGamepadID(mk8_partner[1])==ids[PAIR_R]);
    assert(SDL_GetGamepadID(extra_pad[1])==ids[SOLO_R] && SDL_GetGamepadID(extra_pad[2])==ids[SOLO_L]);
    check_pulse(1,0,PAIR_L); check_pulse(1,1,PAIR_R); check_motion(1,PAIR_R,true);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    tips_before=assignment_tips;
    assert(edit(MK8_EDIT_ASSIGN,0,0)==MK8_EDIT_LISTEN);
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,true);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,true);
    assert(assignment_tips==tips_before+1 && !strcmp(assignment_tip,"This controller is already assigned to Player 2."));
    button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,false);
    button(sticks[PAIR_R],SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,false);
    assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==0);
    assert(mk8_editor.slots[1][0]==ids[PAIR_L] && mk8_editor.slots[1][1]==ids[PAIR_R]);
    shoulders(usb); // The current row can select its own controller again.
    assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY && assignment_tips==tips_before+1);
    assert(edit(MK8_EDIT_KEYBOARD,1,0)==MK8_EDIT_READY && mk8_assigned_keyboard()==-1);
    assert(edit(MK8_EDIT_SWAP,0,1)==MK8_EDIT_READY);
    mk8_tip_sync(); mk8_control_tips(false,&tips);
    assert(tips.source==MK8_TIP_KEYBOARD && !strcmp(tips.label[MK8_TIP_CONFIRM],"K"));
    button(usb,SDL_GAMEPAD_BUTTON_EAST,true);
    assert(!(mk8_controller_p1_navigation()&1));
    button(usb,SDL_GAMEPAD_BUTTON_EAST,false);
    SDL_Event key={0}; key.type=SDL_EVENT_KEY_DOWN; key.key.scancode=SDL_SCANCODE_K;
    input_handle_event(&key); mk8_tip_sync();
    assert((mk8_controller_p1_navigation()&1) && mk8_assigned_keyboard()==-1);
    key.type=SDL_EVENT_KEY_UP; input_handle_event(&key); mk8_tip_sync();
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
    mk8_tip_sync(); mk8_control_tips(false,&tips);
    assert(tips.source==MK8_TIP_GENERIC && pad==SDL_GetGamepadFromID(spare));
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_KEYBOARD,1,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_SWAP,0,1)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(!pad && mk8_assigned_keyboard()==0 && SDL_GetGamepadID(extra_pad[0])==spare);
    mk8_tip_sync(); mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_KEYBOARD);
    assert(SDL_GetGamepadID(extra_pad[1])==ids[SOLO_R] && SDL_GetGamepadID(extra_pad[2])==ids[SOLO_L]);
    // A hidden keyboard stays assigned on cancel and moves only when a visible player claims it.
    assert(edit(MK8_EDIT_BEGIN,4,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_KEYBOARD,3,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,0,0)==MK8_EDIT_LISTEN);
    shoulders(sticks[PRO]);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED && mk8_assigned_keyboard()==3);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    assert(edit(MK8_EDIT_KEYBOARD,1,1)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED && mk8_assigned_keyboard()==3);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_CLEAR_ALL,0,0)==MK8_EDIT_LISTEN);
    shoulders(sticks[PRO]);
    shoulders(usb);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(mk8_assigned_keyboard()==3 && !extra_pad[2] && SDL_GetGamepadID(extra_pad[1])==ids[SOLO_R]);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    assert(edit(MK8_EDIT_KEYBOARD,1,1)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED && mk8_assigned_keyboard()==1 && !extra_pad[0]);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    shoulders(usb);
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
    assert(SDL_DetachVirtualJoystick(spare)); pump();
    assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_FAILED);
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED && !extra_pad[0]);
    SDL_CloseJoystick(usb);
    assert(mk8_assign_gamepads(NULL));
}

#include "title_input.inc"

static SDL_Thread *start_lan_worker(void) {
    assert(mk8_reserve_lan_registration());
    SDL_Thread *worker=SDL_CreateThread(request_players,"Stock LAN two-pad applet",(void *)(intptr_t)2);
    assert(worker);
    Uint64 until=SDL_GetTicks()+2000;
    while (!SDL_GetAtomicInt(&core_released) && SDL_GetTicks()<until) SDL_Delay(1);
    assert(SDL_GetAtomicInt(&core_released) && !mk8_applet_request);
    return worker;
}

static void check_lan_worker_without_ui(void) {
    attach(PRO); attach(SOLO_L); pump();
    SDL_Thread *worker=start_lan_worker();
    Uint64 until=SDL_GetTicks()+5250;
    while (SDL_GetTicks()<until) {
        assert(mk8_lan_registration_alive(true)); // Waiting for a player at a live picker is fine.
        SDL_Delay(20);
    }
    assert(SDL_GetAtomicInt(&core_released));
    until=SDL_GetTicks()+6500;
    while (SDL_GetAtomicInt(&core_released) && SDL_GetTicks()<until) SDL_Delay(10);
    assert(!SDL_GetAtomicInt(&core_released)); // A stopped picker must release the guest worker.
    int confirmed;
    SDL_WaitThread(worker,&confirmed);
    assert(!confirmed && !mk8_controller_join_players());
    detach_title_pad(PRO); detach_title_pad(SOLO_L);
}

static void check_lan_p2_enrollment(void) {
    attach(PRO); attach(SOLO_L); attach(SOLO_R); pump();
    assert((mk8_live_seats()&3)==3);
    SDL_Thread *worker=start_lan_worker();
    assert(mk8_lan_input_active(true)==1);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,true);
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,false);
    assert(mk8_lan_input_active(true)==2);
    assert(title_pad_seat(ids[PRO])==0 && title_pad_seat(ids[SOLO_L])==1 && title_pad_seat(ids[SOLO_R])==2);
    for (int apply=0; apply<2; ++apply) {
        if (apply) worker=start_lan_worker();
        assert(mk8_lan_enroll_p2(true)==0);
        Uint64 until=SDL_GetTicks()+2000;
        while (mk8_controller_join_players()!=2 && SDL_GetTicks()<until) pump();
        int row=-1;
        assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==1 && mk8_controller_join_keyboard());
        assert(mk8_editor.slots[0][0]==ids[PRO] && !mk8_editor.slots[1][0]);
        assert(title_pad_seat(ids[SOLO_L])==1 && title_pad_seat(ids[SOLO_R])==2);
        if (apply) {
            title_key(SDL_SCANCODE_RETURN,false); pump();
            assert(mk8_edit_view(NULL,0,NULL)==MK8_EDIT_READY && mk8_assigned_keyboard()<0);
        }
        SDL_GamepadButton action=apply ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH;
        button(sticks[PRO],action,true); button(sticks[PRO],action,false);
        int result;
        until=SDL_GetTicks()+2000;
        while ((result=mk8_lan_enroll_p2(true))==0 && SDL_GetTicks()<until) pump();
        assert(result==(apply ? 1 : -1));
        assert(SDL_GetAtomicInt(&core_released) && mk8_finish_lan_registration(result>0));
        int confirmed;
        SDL_WaitThread(worker,&confirmed);
        assert(confirmed==(apply ? 2 : 0) && !SDL_GetAtomicInt(&core_released));
        assert(title_pad_seat(ids[PRO])==0 && title_pad_seat(ids[SOLO_R])==2);
        if (!apply) assert(title_pad_seat(ids[SOLO_L])==1 && mk8_assigned_keyboard()<0);
    }
    assert(mk8_assigned_keyboard()==1 && !extra_pad[0]);
    applet_key_state(SDL_SCANCODE_K,true);
    assert(!guest_buttons(0) && guest_buttons(1)==(1ull<<BIND_A));
    applet_key_state(SDL_SCANCODE_K,false);
    // A native picker can disappear with both players still holding Confirm.
    assert(mk8_lan_enroll_p2(true)==0);
    Uint64 until=SDL_GetTicks()+2000;
    while (mk8_controller_join_players()!=2 && SDL_GetTicks()<until) pump();
    assert(mk8_controller_join_players()==2);
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFTX,24000));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,true);
    applet_key_state(SDL_SCANCODE_D,true);
    applet_key_state(SDL_SCANCODE_K,true);
    assert(!guest_buttons(0) && !guest_buttons(1));
    assert(mk8_lan_enroll_p2(false)==-1);
    assert(!guest_buttons(0) && !guest_buttons(1)); // Before SDL sees the abandoned request.
    pump();
    assert(!mk8_controller_join_players() && !mk8_editor.rows && !guest_buttons(0) && !guest_buttons(1));
    Cpu cpu={0};
    for (unsigned player=0; player<2; ++player) {
        uint64_t state[5];
        fill_state(&cpu,(uint8_t *)state,player,false);
        assert(!state[2] && !state[3]);
    }
    assert(SDL_SetJoystickVirtualAxis(sticks[PRO],SDL_GAMEPAD_AXIS_LEFTX,0));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,false);
    applet_key_state(SDL_SCANCODE_D,false);
    applet_key_state(SDL_SCANCODE_K,false);
    assert(!guest_buttons(0) && !guest_buttons(1));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,true);
    applet_key_state(SDL_SCANCODE_K,true);
    assert(guest_buttons(0)==(1ull<<BIND_A) && guest_buttons(1)==(1ull<<BIND_A));
    button(sticks[PRO],SDL_GAMEPAD_BUTTON_EAST,false);
    applet_key_state(SDL_SCANCODE_K,false);
    detach_title_pad(PRO); detach_title_pad(SOLO_L); detach_title_pad(SOLO_R);
}

// The production Steam bridge exposes both simulated GameInput devices through SDL.
void check_gameinput_title(SDL_JoystickID first, SDL_JoystickID second, uint32_t *buttons) {
    pump();
    title_ready(true);
    *buttons=4; pump(); // GameInput A
    *buttons=0; pump();
    title_accepted();
    assert(title_pad_seat(second)==0 && title_pad_seat(first)>0);
    assert(!extra_pad[1] && !extra_pad[2]);
    title_ready(true); title_pointer(true); title_accepted();
    assert(title_pad_seat(second)==0 && title_pad_seat(first)>0);
    *buttons=4; pump();
    assert(guest_buttons(0) && !guest_buttons(1));
    *buttons=0; pump();
    title_ready(true); title_key(SDL_SCANCODE_K,false); title_accepted();
    assert(mk8_assigned_keyboard()==0 && title_pad_seat(second)>0);
}

static void check_wii_wake_button(SDL_Joystick *j, int button) {
    Mk8WiiWake *wake = mk8_wii_wake(pad);
    assert(wake);
    wake->opened = SDL_GetTicks();
    assert(SDL_SetJoystickVirtualButton(j, button, true));
    pump();
    assert(!guest_buttons(0));
    wake->opened -= 100;
    recompute_pad();
    assert(!guest_buttons(0));
    assert(SDL_SetJoystickVirtualButton(j, button, false));
    pump();
    assert(SDL_SetJoystickVirtualButton(j, button, true));
    pump();
    assert(guest_buttons(0) == (1ull << BIND_A));
    assert(SDL_SetJoystickVirtualButton(j, button, false));
    pump();
}

static void remote_motion(SDL_Joystick *j,float x,float y) {
    float a[]={x,y,0}, gyro[]={0,0,0};
    uint64_t stamp=SDL_GetTicksNS();
    assert(SDL_SendJoystickVirtualSensorData(j,SDL_SENSOR_ACCEL,stamp,a,3));
    assert(SDL_SendJoystickVirtualSensorData(j,SDL_SENSOR_GYRO,stamp,gyro,3));
    pump();
    mk8_title_pump();
}

static void check_remote_drive(SDL_Joystick *j, bool upright) {
    const uint64_t gas=1ull<<BIND_A, brake=1ull<<BIND_B, drift=1ull<<BIND_R;
    int accel=upright ? 15 : 18;
    test_remote_mode=MK8_REMOTE_RACE;
    for (int trigger=16; trigger<=(upright ? 16 : 17); trigger++) {
        int other=upright ? 23 : 33-trigger;
        button(j,trigger,true);
        assert(guest_buttons(0)==brake);
        button(j,trigger,false);
        button(j,accel,true);
        button(j,trigger,true);
        assert(guest_buttons(0)==(gas|drift));
        button(j,other,true);
        assert(guest_buttons(0)==(gas|drift|brake));
        button(j,other,false);
        button(j,accel,false);
        assert(guest_buttons(0)==drift);
        button(j,trigger,false);
        assert(!guest_buttons(0));
    }
    struct Mk8ControlTips guide;
    mk8_control_tips(false,&guide);
    assert(guide.drift_chord && guide.guide[4]==0xe043);
    test_assists=MK8_AUTO_ACCEL;
    mk8_control_tips(false,&guide);
    assert(!guide.drift_chord && guide.guide[1]==(upright ? 0xe041 : 0xe047));
    assert(guide.guide[3]==(upright ? 0xe04b : 0xe042) && guide.guide[5]==(upright ? 0xe04a : 0xe046));
    button(j,16,true);
    assert(guest_buttons(0)==drift);
    button(j,upright ? 23 : 17,true);
    assert(guest_buttons(0)==(drift|brake));
    button(j,16,false);
    assert(guest_buttons(0)==brake);
    button(j,upright ? 23 : 17,false);
    if (!upright) {
        button(j,22,true);
        expect_sticks(0,-32767,0,0,0);
        assert(!(guest_buttons(0)&(1ull<<BIND_L)));
        button(j,22,false);
        button(j,15,true);
        assert(guest_buttons(0)==(1ull<<BIND_L));
        button(j,15,false);
    }
    test_assists=MK8_TILT;
    button(j,upright ? 9 : 15,true);
    assert(guest_buttons(0)==(1ull<<BIND_X));
    button(j,upright ? 9 : 15,false);
    if (upright) {
        assert(SDL_SetJoystickVirtualAxis(j,4,32767) && SDL_SetJoystickVirtualAxis(j,1,-25000));
        pump();
        assert(guest_buttons(0)&(1ull<<BIND_L));
        expect_sticks(0,0,25000,0,0);
        assert(SDL_SetJoystickVirtualAxis(j,4,-32768) && SDL_SetJoystickVirtualAxis(j,1,0));
        pump();
    } else {
        for (int dir=22; dir<=25; dir++) {
            button(j,dir,true);
            assert((guest_buttons(0)&0xffff)==(1ull<<BIND_L));
            expect_sticks(0,0,dir==25 ? 32767 : dir==24 ? -32767 : 0,0,0);
            button(j,dir,false);
            assert(!(guest_buttons(0)&0xffff));
            if (dir>=24) {
                expect_sticks(0,0,dir==25 ? 32767 : -32767,0,0);
                SDL_Delay(60);
                pump();
                expect_sticks(0,0,0,0,0);
            }
        }
    }
    remote_motion(j,0,9.81f);
    remote_motion(j,9.81f,0);
    assert(!guest_buttons(0));
    remote_motion(j,0,23);
    assert(guest_buttons(0)==drift);
    SDL_Delay(80);
    remote_motion(j,0,25);
    assert(!guest_buttons(0));
    button(j,16,true);
    test_remote_mode=MK8_REMOTE_PAUSE;
    pump();
    assert(!guest_buttons(0));
    button(j,16,false);
    remote_motion(j,0,9.81f);
    remote_motion(j,0,23);
    assert(!guest_buttons(0));
    test_remote_mode=MK8_REMOTE_RACE;
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_BACK;
    button(j,16,true);
    assert(guest_buttons(0)==(upright ? brake : drift));
    button(j,16,false);
    g_bind_pad[BIND_A]=SDL_GAMEPAD_BUTTON_EAST;
    test_remote_mode=MK8_REMOTE_MENU;
}

static void check_nunchuk_center(void) {
    Mk8WiiWake wake={.nunchuk=true,.motion=true};
    Uint8 report[22]={0x35,0,0,0,0,0,215,128,0,0,1,0};
    assert(!mk8_nunchuk_report(&wake,report,11));
    report[11]=2; // Interleaved MotionPlus gyro.
    assert(!mk8_nunchuk_report(&wake,report,sizeof report));
    report[11]=0;
    report[10]=0; // Extension disconnected.
    assert(!mk8_nunchuk_report(&wake,report,sizeof report));
    report[10]=1;
    for (int i=0;i<30;i++) assert(mk8_nunchuk_report(&wake,report,sizeof report));
    assert(wake.corrected && !wake.center[0] && wake.axis[0]==32767 && !wake.axis[1]);
    report[6]=125; report[7]=131;
    for (int i=0;i<6;i++) assert(mk8_nunchuk_report(&wake,report,sizeof report));
    assert(wake.center[0]==125 && wake.center[1]==131 && !wake.axis[0] && !wake.axis[1]);
    Uint8 plain[11]={0x32,0,0,40,215,0,0,0,3};
    assert(mk8_nunchuk_report(&wake,plain,sizeof plain));
    assert(wake.axis[0]==-32767 && wake.axis[1]==-32767);
    wake=(Mk8WiiWake){.nunchuk=true};
    plain[3]=128; plain[4]=128;
    for (int i=0;i<8;i++) assert(mk8_nunchuk_report(&wake,plain,sizeof plain));
    assert(!wake.corrected && wake.center[0]==128 && !wake.axis[0] && !wake.axis[1]);
    wake=(Mk8WiiWake){.nunchuk=true};
    report[6]=128; report[7]=40; report[11]=3; // C and Z released without MotionPlus.
    assert(mk8_nunchuk_report(&wake,report,sizeof report));
    assert(!wake.axis[0] && wake.axis[1]==32767 && !wake.center[1]);
    assert(!mk8_nunchuk_report(&wake,report,12));
    assert(mk8_nunchuk_report(&wake,plain,sizeof plain));
    assert(!wake.axis[0] && !wake.axis[1]);
}

static const char nunchuk_mapping[]="*,*,a:b0,b:b1,back:b4,dpdown:b12,dpleft:b13,dpright:b14,"
        "dpup:b11,guide:b5,leftshoulder:b9,lefttrigger:a4,leftx:a0,lefty:a1,start:b6,x:b2,y:b3,";

static void check_nunchuk(SDL_VirtualJoystickDesc d) {
    check_nunchuk_center();
    d.name = "Nintendo Wii Remote with Nunchuk";
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    ids[PRO] = SDL_AttachVirtualJoystick(&d);
    SDL_Joystick *j = sticks[PRO] = SDL_OpenJoystick(ids[PRO]);
    assert(j && SDL_SetGamepadMapping(ids[PRO], nunchuk_mapping));
    assert(SDL_SetJoystickVirtualAxis(j,4,-32768));
    pump();
    assert(pad && SDL_GetGamepadID(pad)==ids[PRO] && !mk8_wii_u_pro(pad));
    check_wii_wake_button(j,15);
    mk8_fix_wii_mapping(pad);
    check_remote_drive(j,true);
    const int buttons[]={15,16,9,17,20,19,18,22,23,24,25};
    const int actions[]={BIND_A,BIND_B,BIND_R,BIND_X,BIND_Y,BIND_PLUS,BIND_MINUS,
                        BIND_UP,BIND_DOWN,BIND_LEFT,BIND_RIGHT};
    for (unsigned i=0;i<SDL_arraysize(buttons);i++) {
        button(j,buttons[i],true);
        assert(guest_buttons(0)==(1ull<<actions[i]));
        button(j,buttons[i],false);
        assert(!guest_buttons(0));
    }
    assert(SDL_SetJoystickVirtualAxis(j,4,32767));
    button(j,9,true);
    assert(guest_buttons(0)==((1ull<<BIND_L)|(1ull<<BIND_R)));
    assert(SDL_SetJoystickVirtualAxis(j,4,-32768));
    button(j,9,false);
    assert(!guest_buttons(0));
    assert(SDL_SetJoystickVirtualAxis(j,0,24000) && SDL_SetJoystickVirtualAxis(j,1,-16000));
    pump();
    expect_sticks(0,24000,16000,0,0);
    Mk8WiiWake *wake=mk8_wii_wake(pad);
    assert(wake && wake->nunchuk);
    wake->hid=raw_handle;
    wake->corrected=true;
    wake->axis[0]=32767;
    raw_read=-1;
    assert(mk8_wii_poll(pad) && wake->lost_at && !wake->hid);
    assert(SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX)==24000);
    assert(!mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTX) && !mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTY));
    assert(!mk8_wii_poll(pad)); // No busy-loop while waiting for a new handle.
    mk8_wii_activity(wake,ids[PRO],SDL_MS_TO_NS(wake->lost_at+1),false);
    assert(wake->last_sdl>wake->lost_at);
    wake->retry_at=0;
    raw_read=sizeof raw_stick;
    assert(mk8_wii_poll(pad) && wake->hid && !wake->lost_at && !mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTX));
    wake->last=SDL_GetTicks()-300;
    assert(mk8_wii_poll(pad) && wake->lost_at && !wake->hid);
    wake->retry_at=0;
    raw_stick[3]=215;
    raw_read=sizeof raw_stick;
    assert(mk8_wii_poll(pad) && !wake->lost_at && mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTX)==32767);
    raw_stick[3]=128;
    raw_read=sizeof raw_stick;
    pump();
    expect_sticks(0,0,0,0,0);
    assert(SDL_SetJoystickVirtualAxis(j,0,0) && SDL_SetJoystickVirtualAxis(j,1,0));
    pump();
    expect_sticks(0,0,0,0,0);
    // A verified neutral SDL center can still steer when only the second reader fails.
    wake->corrected=false;
    wake->opened=SDL_GetTicks()-100;
    for (int i=0;i<6;++i) {
        raw_read=sizeof raw_stick;
        assert(mk8_wii_poll(pad));
    }
    assert(wake->sdl_centered && wake->hid);
    assert(SDL_SetJoystickVirtualAxis(j,0,18000));
    pump();
    assert(!wake->corrected && mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTX)==18000);
    raw_read=-1;
    assert(mk8_wii_poll(pad) && wake->lost_at && mk8_stick_axis(pad,SDL_GAMEPAD_AXIS_LEFTX)==18000);
    assert(SDL_SetJoystickVirtualAxis(j,0,0));
    pump();
    check_motion(0,PRO,false);
    struct Mk8ControlTips tips;
    test_remote_mode=MK8_REMOTE_PARTS;
    mk8_tip_sync();
    mk8_control_tips(false,&tips);
    assert(tips.remote && tips.nunchuk && mk8_remote_active(0));
    struct Mk8AssistTips assists;
    mk8_assist_tips(0,&assists);
    assert(assists.remote && !strcmp(assists.label[1],"Z") && !strcmp(assists.label[2],"C") && !strcmp(assists.label[3],"1"));
    assert(!memcmp(tips.guide,u"\ue042\ue043\ue049\ue04b\ue043\ue04a",sizeof tips.guide));
    assert(!strcmp(mk8_prompt_label(2,NULL),"1") && !strcmp(mk8_prompt_label(4,NULL),"Z"));
    mk8_control_tips(true,&tips);
    assert(!strcmp(tips.label[MK8_TIP_CONFIRM],"A") && !strcmp(tips.label[MK8_TIP_BACK],"B"));
    check_camera_inputs=true;
    g_settings.dpad_move=true;
    button(j,25,true);
    assert(!guest_buttons(0) && camera_direction==1);
    expect_sticks(0,0,0,0,0);
    button(j,25,false);
    check_camera_inputs=false;
    button(j,24,true);
    assert(guest_buttons(0) & (1ull<<BIND_LEFT));
    expect_sticks(0,-32767,0,0,0);
    button(j,24,false);
    g_settings.dpad_move=false;
    test_remote_mode=MK8_REMOTE_MENU;
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY && mk8_edit_has_remote());
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED && !mk8_edit_has_remote());
    uint32_t revision=texpatch_generation();
    detach_title_pad(PRO);
    assert(!mk8_remote_active(0));
    mk8_control_tips(false,&tips);
    assert(tips.nunchuk && revision==texpatch_generation());
    SDL_Event key={.type=SDL_EVENT_KEY_DOWN};
    key.key.scancode=SDL_SCANCODE_F1;
    mk8_tip_event(&key,true);
    mk8_tip_sync();
    mk8_control_tips(true,&tips);
    assert(!tips.remote && tips.source==MK8_TIP_KEYBOARD);
}

static void check_wii_remote(void) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    SDL_VirtualJoystickSensorDesc motion[] = {{SDL_SENSOR_ACCEL, 100}, {SDL_SENSOR_GYRO, 100}};
    d.sensors = motion;
    d.nsensors = SDL_arraysize(motion);
    d.SetSensorsEnabled = sensors;
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = 0x057e;
    d.product_id = 0x0306;
    d.name = "Nintendo Wii Remote";
    d.nbuttons = 26;
    d.userdata = &buzzing[PRO];
    d.Rumble = rumble;
    const char *stock = "*,*,a:b0,b:b1,back:b4,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,"
        "guide:b5,start:b6,x:b2,y:b3,";
    const int buttons[] = {18, 17, 15, 16, 20, 19, 25, 24, 22, 23};
    const int actions[] = {BIND_A, BIND_B, BIND_L, BIND_R, BIND_Y, BIND_PLUS,
                           BIND_UP, BIND_DOWN, BIND_LEFT, BIND_RIGHT};
    for (int pass = 0; pass < 2; ++pass) {
        ids[PRO] = SDL_AttachVirtualJoystick(&d);
        SDL_Joystick *j = sticks[PRO] = SDL_OpenJoystick(ids[PRO]);
        assert(j && SDL_SetGamepadMapping(ids[PRO], stock));
        if (!pass) scan_gamepads();
        pump();
        assert(pad && SDL_GetGamepadID(pad) == ids[PRO] && !mk8_wii_u_pro(pad));
        check_wii_wake_button(j, 18);
        check_remote_drive(j,false);
        for (unsigned i = 0; i < SDL_arraysize(buttons); ++i) {
            assert(SDL_SetJoystickVirtualButton(j, buttons[i], true));
            pump();
            assert(guest_buttons(0) == (1ull << actions[i]));
            assert(SDL_SetJoystickVirtualButton(j, buttons[i], false));
            pump();
            assert(!guest_buttons(0));
        }
        struct Mk8ControlTips tips;
        mk8_control_tips(false, &tips);
        assert(!strcmp(tips.label[MK8_TIP_CONFIRM], "2") && !strcmp(tips.label[MK8_TIP_BACK], "1"));
        bool remote=false;
        assert(tips.remote && !strcmp(mk8_prompt_label(0,&remote), "2") && remote);
        assert(!memcmp(tips.guide,u"\ue048\ue047\ue041\ue041\ue043\ue042",sizeof tips.guide));
        assert(!strcmp(mk8_prompt_label(1,NULL), "1"));
        assert(!strcmp(mk8_prompt_label(3,NULL), "Minus") && !strcmp(mk8_prompt_label(5,NULL), "B"));
        assert(mk8_remote_active(0) && !mk8_remote_active(1));
        uint32_t revision=texpatch_generation();
        test_remote_mode=MK8_REMOTE_PARTS;
        mk8_tip_sync();
        assert(texpatch_generation()!=revision && !strcmp(mk8_prompt_label(2,NULL),"Minus"));
        test_remote_mode=MK8_REMOTE_PAUSE;
        mk8_tip_sync();
        assert(!mk8_prompt_label(2,NULL));
        struct Mk8AssistTips assists;
        mk8_assist_tips(0,&assists);
        assert(assists.remote && !strcmp(assists.label[0],"Minus") && !strcmp(assists.label[1],"A") &&
               !strcmp(assists.label[2],"B") && !assists.label[3][0]);
        int keyboard=mk8_assigned_keyboard();
        mk8_set_assigned_keyboard(1);
        mk8_tip_sync();
        mk8_assist_tips(1,&assists);
        assert(assists.source==MK8_TIP_KEYBOARD && !assists.remote && !strcmp(assists.label[1],bind_key_label(g_bind_key[BIND_L])));
        mk8_set_assigned_keyboard(keyboard);
        mk8_tip_sync();
        for (int mode = MK8_REMOTE_PARTS; mode <= MK8_REMOTE_RACE; ++mode) {
            test_remote_mode = mode;
            button(j, 20, true);
            assert(guest_buttons(0) == (1ull << BIND_X));
            test_remote_mode = MK8_REMOTE_PAUSE;
            button(j, 19, true);
            assert(!(guest_buttons(0) & (1ull << BIND_Y)));
            button(j, 19, false);
            button(j, 20, false);
            button(j, 20, true);
            assert(guest_buttons(0) == (1ull << BIND_Y));
            button(j, 20, false);
        }
        check_camera_inputs=true;
        button(j, 22, true);
        assert(!guest_buttons(0) && camera_direction == -1);
        check_camera_inputs=false;
        assert(guest_buttons(0) == (1ull << BIND_LEFT));
        button(j, 22, false);
        test_remote_mode=MK8_REMOTE_RACE;
        g_bind_pad[BIND_X]=SDL_GAMEPAD_BUTTON_BACK;
        button(j, 20, true);
        assert(guest_buttons(0) == (1ull << BIND_Y));
        button(j, 20, false);
        g_bind_pad[BIND_X]=SDL_GAMEPAD_BUTTON_NORTH;
        check_camera_inputs=true;
        button(j, 23, true);
        assert(guest_buttons(0) == (1ull << BIND_L));
        button(j, 23, false);
        check_camera_inputs=false;
        test_remote_mode=MK8_REMOTE_MENU;
        check_motion(0, PRO, true);
        check_pulse(0, 0, DEVICE_COUNT);
        check_pulse(0, 1, DEVICE_COUNT);
        if (pass) {
            attach_as(PAIR_L, PRO);
            pump();
            assert(edit(MK8_EDIT_BEGIN, 2, 0) == MK8_EDIT_READY);
            assert(edit(MK8_EDIT_CLEAR_ALL, 0, 0) == MK8_EDIT_LISTEN);
            shoulders(sticks[PAIR_L]);
            assert(mk8_edit_has_remote() && mk8_edit_owner(ids[PRO])<0);
            button(j, 15, true);  // A + B joins the remote as Player 2.
            button(j, 16, true);
            button(j, 15, false);
            button(j, 16, false);
            assert(edit(MK8_EDIT_APPLY, 0, 0) == MK8_EDIT_APPLIED);
            assert(!mk8_remote_active(0) && mk8_remote_active(1));
            mk8_control_tips(false, &tips);
            mk8_prompt_label(0,&remote);
            assert(!remote && !tips.remote);
            mk8_tip_sync();
            mk8_assist_tips(1,&assists);
            assert(assists.remote && !strcmp(assists.label[1],"A"));
            mk8_assist_tips(0,&assists);
            assert(!assists.remote && !strcmp(assists.label[1],"L"));
            test_remote_mode=MK8_REMOTE_RACE;
            button(j, 20, true);
            assert(!guest_buttons(0) && guest_buttons(1) == (1ull << BIND_X));
            button(j, 20, false);

            // The +/- editor owns P2 until Apply. An extension swap must not
            // start a second assignment applet or rejoin without C + Z.
            test_remote_mode=MK8_REMOTE_MENU;
            assert(edit(MK8_EDIT_BEGIN,2,1)==MK8_EDIT_READY);
            detach_title_pad(PRO);
            int row=-1;
            assert(mk8_edit_view(NULL,0,&row)==MK8_EDIT_LISTEN && row==1);
            assert(!(mk8_live_seats()&2) && guest_connected(1) && !guest_buttons(1));
            assert(!guest_connected(2) && input_players()==2);
            SDL_VirtualJoystickDesc extension=d;
            extension.name="Nintendo Wii Remote with Nunchuk";
            extension.naxes=SDL_GAMEPAD_AXIS_COUNT;
            ids[PRO]=SDL_AttachVirtualJoystick(&extension);
            j=sticks[PRO]=SDL_OpenJoystick(ids[PRO]);
            assert(j && SDL_SetGamepadMapping(ids[PRO],nunchuk_mapping));
            assert(SDL_SetJoystickVirtualAxis(j,4,-32768));
            pump();
            assert(!mk8_editor.slots[1][0] && !extra_pad[0] && guest_connected(1));
            Mk8WiiWake *wake=mk8_wii_wake(SDL_GetGamepadFromID(ids[PRO]));
            assert(wake && wake->nunchuk);
            wake->opened-=100; // Press C + Z after the wake button guard expires.
            button(j,9,true);
            assert(!mk8_editor.slots[1][0]);
            assert(SDL_SetJoystickVirtualAxis(j,4,32767));
            pump();
            assert(mk8_editor.slots[1][0]==ids[PRO] && !extra_pad[0]);
            uint16_t names[2][80];
            assert(mk8_edit_view(names,2,NULL)==MK8_EDIT_READY);
            assert(!memcmp(names[1],u"Wii Remote + Nunchuk",sizeof u"Wii Remote + Nunchuk"));
            button(j,9,false);
            assert(SDL_SetJoystickVirtualAxis(j,4,-32768));
            pump();
            assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED);
            assert(!mk8_edit_seats && extra_pad[0] && SDL_GetGamepadID(extra_pad[0])==ids[PRO]);

            assert(edit(MK8_EDIT_BEGIN,2,1)==MK8_EDIT_READY);
            detach_title_pad(PRO);
            assert(guest_connected(1) && !guest_buttons(1));
            assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
            assert(!guest_connected(1) && !mk8_edit_seats);
        } else detach_title_pad(PRO);
        assert(!mk8_remote_active(0) && !mk8_remote_active(1));
        if (pass) detach_title_pad(PAIR_L);
        else {
            mk8_control_tips(false,&tips);
            assert(tips.remote && !tips.nunchuk);
            mk8_remote_tip_until=SDL_GetTicks();
            mk8_tip_sync();
            mk8_control_tips(false,&tips);
            assert(!tips.remote);
            check_nunchuk(d);
        }
    }
    // Hotplug after opening registration, including a second unassigned remote.
    assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY && !mk8_edit_has_remote());
    assert(edit(MK8_EDIT_ASSIGN,1,0)==MK8_EDIT_LISTEN);
    SDL_JoystickID remotes[2];
    for(int i=0;i<2;i++) {
        remotes[i]=SDL_AttachVirtualJoystick(&d);
        assert(remotes[i] && SDL_SetGamepadMapping(remotes[i],stock));
        pump();
        assert(mk8_edit_has_remote() && mk8_edit_owner(remotes[i])<0);
    }
    assert(SDL_DetachVirtualJoystick(remotes[0]));
    pump();
    assert(mk8_edit_remote_until==UINT64_MAX);
    assert(SDL_DetachVirtualJoystick(remotes[1]));
    pump();
    assert(mk8_edit_has_remote() && mk8_edit_remote_until<=SDL_GetTicks()+2000);
    d.name="Nintendo Wii Remote with Nunchuk";
    d.naxes=SDL_GAMEPAD_AXIS_COUNT;
    SDL_JoystickID attached=SDL_AttachVirtualJoystick(&d);
    assert(attached && SDL_SetGamepadMapping(attached,nunchuk_mapping));
    pump();
    assert(mk8_edit_remote_until==UINT64_MAX);
    assert(SDL_DetachVirtualJoystick(attached));
    pump();
    assert(mk8_edit_has_remote() && mk8_edit_remote_until<=SDL_GetTicks()+2000);
    mk8_edit_remote_until=SDL_GetTicks();
    assert(!mk8_edit_has_remote());
    assert(edit(MK8_EDIT_CANCEL,0,0)==MK8_EDIT_CLOSED);
}

static void check_wii_u_pro(void) {
    // Synthetic 0x3d reports in LX, RX, LY, RY order, including both sticks held at wake.
    Mk8WiiWake wake = {0};
    Uint8 held[22] = {0x3d, 0x80,12, 0,4, 0,4, 0x80,12};
    Uint8 rest[22] = {0x3d, 0x3b,8, 0xd9,7, 0xaf,7, 0xb2,7};
    assert(!mk8_wii_report(&wake, held, 9));
    for (int i=0; i<50; ++i) assert(mk8_wii_report(&wake, held, sizeof held));
    assert(wake.corrected && !wake.center[0] && !wake.axis[0]);
    for (int i=0; i<8; ++i) assert(mk8_wii_report(&wake, rest, sizeof rest));
    assert(wake.center[0]==2107 && wake.center[1]==1967 && wake.center[2]==2009 && wake.center[3]==1970);
    for (int i=0; i<50; ++i) assert(mk8_wii_report(&wake, held, sizeof held));
    assert(wake.axis[0]==32767 && wake.axis[1]>30000 && wake.axis[2]<-30000 && wake.axis[3]==-32767);
    assert(mk8_wii_report(&wake, rest, sizeof rest));
    for (int i=0; i<4; ++i) assert(!wake.axis[i]);
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = 0x057e;
    d.product_id = 0x0330;
    d.name = "Nintendo Wii U Pro Controller";
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.userdata = &buzzing[PRO];
    d.Rumble = rumble;
    ids[PRO] = SDL_AttachVirtualJoystick(&d);
    SDL_Joystick *j = sticks[PRO] = SDL_OpenJoystick(ids[PRO]);
    assert(j);
    // Reproduce the Bluetooth mapping reported by SDL 3.4.18, including the absent hat.
    const char *stock = "*,*,a:b0,b:b1,back:b4,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,"
        "guide:b5,leftshoulder:b9,leftstick:b7,lefttrigger:a4,leftx:a0,lefty:a1,rightshoulder:b10,"
        "rightstick:b8,righttrigger:a5,rightx:a2,righty:a3,start:b6,x:b2,y:b3,";
    assert(SDL_SetGamepadMapping(ids[PRO], stock));
    SDL_FlushEvent(SDL_EVENT_GAMEPAD_ADDED); // A controller already present at startup.
    scan_gamepads();
    char *mapping = SDL_GetGamepadMapping(pad);
    assert(mapping && strstr(mapping, ",dpdown:h0.4,") && strstr(mapping, ",dpup:b11,"));
    SDL_free(mapping);
    check_wii_wake_button(j, SDL_GAMEPAD_BUTTON_EAST);
    assert(SDL_SetJoystickVirtualButton(j, 11, true));
    pump();
    assert(guest_buttons(0) == (1ull << BIND_UP));
    assert(SDL_SetJoystickVirtualButton(j, 11, false));
    attach_as(PAIR_L, PRO);
    pump();
    assert(edit(MK8_EDIT_BEGIN, 2, 0) == MK8_EDIT_READY);
    assert(edit(MK8_EDIT_CLEAR_ALL, 0, 0) == MK8_EDIT_LISTEN);
    assert(!mk8_edit_has_remote()); // Wii U Pro uses the usual shoulders.
    shoulders(j);
    shoulders(sticks[PAIR_L]);
    assert(edit(MK8_EDIT_APPLY, 0, 0) == MK8_EDIT_APPLIED);
    assert(SDL_GetGamepadID(pad) == ids[PRO] && !mk8_camera_sideways(0));
    // A new SDL attachment must reclaim P1 and restore the D-pad without disturbing P2.
    detach_title_pad(PRO);
    assert(!pad && SDL_GetGamepadID(extra_pad[0]) == ids[PAIR_L]);
    ids[PRO] = SDL_AttachVirtualJoystick(&d);
    j = sticks[PRO] = SDL_OpenJoystick(ids[PRO]);
    assert(j && SDL_SetGamepadMapping(ids[PRO], stock));
    pump();
    assert(SDL_GetGamepadID(pad) == ids[PRO] && SDL_GetGamepadID(extra_pad[0]) == ids[PAIR_L]);
    check_wii_wake_button(j, SDL_GAMEPAD_BUTTON_EAST);
    const int directions[] = {BIND_UP, BIND_DOWN, BIND_LEFT, BIND_RIGHT};
    for (unsigned i = 0; i < SDL_arraysize(directions); ++i) {
        assert(SDL_SetJoystickVirtualButton(j, 11 + i, true));
        pump();
        assert(guest_buttons(0) == (1ull << directions[i]));
        assert(SDL_SetJoystickVirtualButton(j, 11 + i, false));
        pump();
        assert(!guest_buttons(0));
    }
    button(j, SDL_GAMEPAD_BUTTON_EAST, true);
    assert(guest_buttons(0) == (1ull << BIND_A));
    struct Mk8ControlTips tips;
    mk8_control_tips(false, &tips);
    assert(tips.source == MK8_TIP_NINTENDO && !strcmp(tips.label[MK8_TIP_CONFIRM], "A"));
    button(j, SDL_GAMEPAD_BUTTON_EAST, false);
    button(j, SDL_GAMEPAD_BUTTON_SOUTH, true);
    assert(guest_buttons(0) == (1ull << BIND_B));
    button(j, SDL_GAMEPAD_BUTTON_SOUTH, false);
    assert(SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767));
    pump();
    assert(guest_buttons(0) == (1ull << BIND_ZR));
    assert(SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, 24000));
    assert(SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTX, -16000));
    pump();
    expect_sticks(0, 24000, 0, -16000, 0);
    check_pulse(0, 0, DEVICE_COUNT);
    check_pulse(0, 1, DEVICE_COUNT);
    check_pulse(1, 0, PAIR_L);
    detach_title_pad(PRO);
    detach_title_pad(PAIR_L);

    // A different SDL layout with the same PID must keep its own bindings.
    d.name = "Nintendo Wii Remote";
    SDL_JoystickID remote_id = SDL_AttachVirtualJoystick(&d);
    SDL_Gamepad *remote = SDL_OpenGamepad(remote_id);
    assert(remote && mk8_tip_device(remote, false, false).source == MK8_TIP_GENERIC);
    SDL_CloseGamepad(remote);
    assert(SDL_DetachVirtualJoystick(remote_id));
}

static void check_eighth_sideways_controller(void) {
    const unsigned seat = 7;
    _Static_assert(EXTRA_PADS >= 7, "the test needs an eighth seat");
    attach(SOLO_L);
    pump();
    SDL_JoystickID slots[1 + EXTRA_PADS][2] = {0};
    slots[seat][0] = ids[SOLO_L];
    assert(mk8_assign_layout(slots, 0, false));
    assert(mk8_camera_sideways(seat));
    assert(!mk8_camera_sideways(seat + 1));
    detach_title_pad(SOLO_L);
    assert(!mk8_camera_sideways(seat));
}

int steam_gamepads_title_test(void);
int main(int argc, char **argv) {
    style_events[nstyle_events++]=&style_event;
    assert(argc == 3);
    assert(SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_COMBINE_JOY_CONS, "1"));
    assert(SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_VERTICAL_JOY_CONS, "1"));
    assert(mk8_init_joycon_input());
    if (!strcmp(argv[2], "wii-default") || !strcmp(argv[2], "wii-disabled")) {
        bool enabled = !strcmp(argv[2], "wii-default");
        assert(SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_WII, !enabled) == enabled);
        return 0;
    }
    assert(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_WII, false)); // Global HIDAPI opt-out.
    assert(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_COMBINE_JOY_CONS,true));
    assert(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_VERTICAL_JOY_CONS,true));
    assert(SDL_Init(SDL_INIT_GAMEPAD));
    int count;
    SDL_JoystickID *physical = SDL_GetJoysticks(&count);
    assert(physical && !count);
    SDL_free(physical);
    if (!strcmp(argv[2], "wii-u-pro")) {
        check_wii_u_pro(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2], "wii-remote")) {
        check_wii_remote(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2], "eighth-sideways")) {
        check_eighth_sideways_controller(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2], "lan-claim")) {
        check_lan_claim(argv[1]); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"lan-p2-enrollment")) {
        check_lan_p2_enrollment(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"lan-worker-no-ui")) {
        check_lan_worker_without_ui(); SDL_Quit(); return 0;
    }
    if(!strncmp(argv[2],"all-reconnect",13)) {
        check_all_reconnect(argv[2]);
        SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"race-disconnect")) {
        check_race_disconnect(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"hotplug-open-failure")) {
        check_hotplug_open_failure(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"prerace-applet")) {
        check_prerace_applet(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"prerace-pair-split")) {
        check_prerace_pair_split(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"prerace-p1-only")) {
        check_prerace_p1_only(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"keyboard-prerace-applet")) {
        check_keyboard_prerace(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"keyboard-splitter")) {
        check_keyboard_splitter(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"prerace-sparse-seats")) {
        check_prerace_sparse_seats(); SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2],"prerace-p1-replacement")) {
        check_prerace_p1_replacement(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"steam-title")) return steam_gamepads_title_test();
    if(!strcmp(argv[2],"title")) {
        check_title_input(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-confirm")) {
        check_title_confirm(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-hotplug")) {
        check_title_hotplug(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"solo-replacement")) {
        check_solo_replacement(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"player-one-claim")) {
        check_player_one_claim(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-reconnect")) {
        check_title_reconnect(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"right-reconnect")) {
        check_right_reconnect(!strcmp(argv[1],"early-add")); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-identical")) {
        check_title_identical(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-manual")) {
        check_title_manual_layout(); SDL_Quit(); return 0;
    }
    if(!strcmp(argv[2],"title-blocked") || !strcmp(argv[2],"title-script")) {
        scripted_input=!strcmp(argv[2],"title-script");
        attach(PRO); attach(PAIR_L); pump();
        SDL_Gamepad *initial=pad; int keyboard=mk8_assigned_keyboard();
        title_ready(true); title_key(SDL_SCANCODE_K,false);
        assert(!mk8_lan_input_active(true));
        button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,true);
        button(sticks[PAIR_L],SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,false);
        assert(pad==initial); assert(mk8_assigned_keyboard()==keyboard); assert(!(guest_buttons(0)&(1ull<<BIND_A)));
        title_ready(false);
        SDL_CloseJoystick(sticks[PAIR_L]); assert(SDL_DetachVirtualJoystick(ids[PAIR_L]));
        SDL_CloseJoystick(sticks[PRO]); assert(SDL_DetachVirtualJoystick(ids[PRO])); pump(); SDL_Quit(); return 0;
    }
    uint16_t empty[4][80];
    mk8_controller_names(empty);
    assert(!memcmp(empty[0], u"Keyboard", sizeof(u"Keyboard")));
    for (unsigned i=1; i<4; i++) assert(!memcmp(empty[i], u"Unassigned", sizeof(u"Unassigned")));
    assert(!_putenv_s("MK8_SETTINGS_LANGUAGE","es"));
    mk8_controller_names(empty);
    assert(!memcmp(empty[0], u"Teclado", sizeof(u"Teclado")));
    assert(!memcmp(empty[1], u"Sin asignar", sizeof(u"Sin asignar")));
    assert(!_putenv_s("MK8_SETTINGS_LANGUAGE",""));
    mk8_controller_names(empty);
    for (int i = 0; i < DEVICE_COUNT; ++i) {
        if (i == 2 && !strcmp(argv[2],"editor")) {
            pump();
            assert(edit(MK8_EDIT_BEGIN,2,0)==MK8_EDIT_READY);
        }
        attach(!strcmp(argv[1], "reverse") ? DEVICE_COUNT - 1 - i : i);
        if (i == 2 && !strcmp(argv[2],"editor")) {
            pump();
            assert(!extra_pad[1]); // Observer opened it, but a live player cannot change mid-dialog.
            assert(edit(MK8_EDIT_APPLY,0,0)==MK8_EDIT_APPLIED && !mk8_explicit_slots);
            assert(SDL_GetGamepadID(extra_pad[1])==ids[PAIR_R]); // No-op Apply resumes normal discovery.
        }
    }
    pump();
    SDL_JoystickID layout[1 + EXTRA_PADS][2] = {
        {ids[PRO], 0}, {ids[PAIR_L], ids[PAIR_R]}, {ids[SOLO_L], 0}, {ids[SOLO_R], 0}
    };
    if (!strcmp(argv[2],"editor")) {
        assert(!SDL_getenv("MK8_GAMEPAD_LAYOUT"));
        check_spare_seats();
        check_pair_split();
        check_live_editor();
        for (int i=0;i<DEVICE_COUNT;i++) {
            SDL_CloseJoystick(sticks[i]);
            assert(SDL_DetachVirtualJoystick(ids[i]));
        }
        pump();
        struct Mk8ControlTips tips;
        mk8_control_tips(false,&tips); assert(tips.source==MK8_TIP_KEYBOARD);
        SDL_Quit(); return 0;
    }
    if (!strcmp(argv[2], "automatic")) {
        assert(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_COMBINE_JOY_CONS,true));
        assert(SDL_GetGamepadID(pad) == ids[PRO]);
        assert(SDL_GetGamepadID(extra_pad[2]) == ids[SOLO_L]);
        assert(SDL_GetGamepadID(extra_pad[3]) == ids[SOLO_R]);
        assert(mk8_assign_gamepads(layout));
    }
    assert(extra_connected(0) && extra_connected(1) && extra_connected(2));
    if (!strcmp(argv[2], "deadzone")) {
        check_stick_deadzone();
        for (int i=0;i<DEVICE_COUNT;i++) {
            SDL_CloseJoystick(sticks[i]);
            assert(SDL_DetachVirtualJoystick(ids[i]));
        }
        pump();
        SDL_Quit();
        return 0;
    }
    check_popup_names();
    check_popup_owner();
    check_blocked_settings_chord();
    if(!strcmp(argv[2],"mixed")) {
        mk8_title_input_phase(MK8_TITLE_PROMPT); pump();
        button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);
        assert(SDL_GetGamepadID(pad)==ids[PRO] && mk8_partner[1] && !(guest_buttons(0)&(1ull<<BIND_A)));
        button(sticks[SOLO_R],SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,false);
        mk8_title_input_phase(MK8_TITLE_INACTIVE); pump();
    }
    const int buttons[] = {SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST,
                           SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST};
    for (int i = 0; i < DEVICE_COUNT; ++i) {
        assert(SDL_SetJoystickVirtualButton(sticks[i], buttons[i], true));
        assert(SDL_SetJoystickVirtualAxis(sticks[i], SDL_GAMEPAD_AXIS_LEFTX, (i + 1) * 1000));
        assert(SDL_SetJoystickVirtualAxis(sticks[i], SDL_GAMEPAD_AXIS_LEFTY, (i + 1) * 100));
    }
    pump();
    assert(pad_buttons == (1u << BIND_X) && pad_lx == 1000 && pad_ly == -100);
    assert(extra_buttons[0] == ((1u << BIND_UP) | (1u << BIND_A)));
    assert(extra_lx[0] == -200 && extra_ly[0] == -2000);
    assert(extra_rx[0] == 300 && extra_ry[0] == 3000);
    assert(extra_buttons[1] == (1u << BIND_A) && extra_lx[1] == 4000 && extra_ly[1] == -400);
    assert(extra_buttons[2] == (1u << BIND_Y) && extra_lx[2] == 5000 && extra_ly[2] == -500);
    check_motion(0, PRO, false);
    check_motion(1, PAIR_R, true);
    check_motion(2, SOLO_L, false);
    check_motion(3, SOLO_R, false);
    check_pulse(0, 1, PRO);
    check_pulse(1, 0, PAIR_L);
    check_pulse(1, 1, PAIR_R);
    check_pulse(2, 1, SOLO_L);
    check_pulse(3, 0, SOLO_R);
    check_batched_pair();

    layout[2][0] = ids[PAIR_R];
    assert(!mk8_assign_gamepads(layout));
    assert(extra_buttons[1] == (1u << BIND_A));
    check_pulse(1, 1, PAIR_R);
    layout[2][0] = ids[SOLO_R];
    layout[3][0] = ids[SOLO_L];
    pulse(2, 0, 1.f);
    expect_buzz(SOLO_L);
    pulse(0, 1, 1.f);
    unsigned before_swap = style_notifications;
    assert(mk8_assign_gamepads(layout));
    assert(style_notifications == before_swap + 1);
    uint16_t names[4][80];
    mk8_controller_names(names);
    assert(!memcmp(names[2], u"Nintendo Switch Joy-Con (R)", sizeof(u"Nintendo Switch Joy-Con (R)")));
    assert(!memcmp(names[3], u"Nintendo Switch Joy-Con (L)", sizeof(u"Nintendo Switch Joy-Con (L)")));
    assert(extra_connected(0) && extra_connected(1) && extra_connected(2));
    expect_buzz(PRO);
    pulse(0, 1, 0.f);
    expect_buzz(DEVICE_COUNT);
    assert(extra_buttons[1] == (1u << BIND_Y) && extra_lx[1] == 5000);
    assert(extra_buttons[2] == (1u << BIND_A) && extra_lx[2] == 4000);
    assert(!mk8_camera_sideways(0) && !mk8_camera_sideways(1));
    assert(mk8_camera_sideways(2) && mk8_camera_sideways(3));
    check_camera_inputs=true;
    int32_t rx=0, ry=0;
    uint64_t direction=1ull<<BTN_RIGHT;
    camera_input(0,&direction,&rx,&ry,false);
    assert(camera_direction==0 && direction==(1ull<<BTN_RIGHT));
    rx=22000;
    camera_input(0,&direction,&rx,&ry,false);
    assert(camera_direction==1 && rx==0 && direction==(1ull<<BTN_RIGHT));
    direction=0; rx=-22000;
    camera_input(2,&direction,&rx,&ry,false);
    assert(camera_direction==0 && rx==-22000);
    direction=1ull<<BTN_LSTICK; rx=0;
    camera_input(2,&direction,&rx,&ry,false);
    assert(camera_direction==1 && direction==0);
    check_camera_inputs=false;
    check_motion(2, SOLO_R, false);
    check_pulse(2, 0, SOLO_R);

    pulse(1, 1, 1.f);
    expect_buzz(PAIR_R);
    assert(SDL_DetachVirtualJoystick(ids[PAIR_L]));
    pump();
    assert(!extra_pad[0] && !extra_buttons[0] && !extra_lx[0]);
    mk8_controller_names(names);
    assert(!memcmp(names[1], u"Unassigned", sizeof(u"Unassigned")));
    assert(!extra_connected(0) && extra_connected(1) && extra_connected(2));
    expect_buzz(DEVICE_COUNT);
    SDL_CloseJoystick(sticks[PAIR_L]);
    attach(PAIR_L);
    pump();
    assert(SDL_GetGamepadID(extra_pad[0])==ids[PAIR_L] && SDL_GetGamepadID(mk8_partner[1])==ids[PAIR_R]);
    check_motion(1, PAIR_R, true);
    check_pulse(1, 0, PAIR_L); check_pulse(1, 1, PAIR_R);
    check_pulse(3, 0, SOLO_L);
    assert(mk8_assign_gamepads(NULL));
    assert(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_COMBINE_JOY_CONS,true));
    for (int i = 0; i < DEVICE_COUNT; ++i) {
        SDL_CloseJoystick(sticks[i]);
        assert(SDL_DetachVirtualJoystick(ids[i]));
    }
    pump();
    mk8_controller_names(names);
    assert(!memcmp(names, empty, sizeof names));
    // Explicitly resetting the control layout releases the disconnected players' reservations.
    input_pads_reassign();
    // In automatic mode SDL can expose the two Joy-Cons as one named device.
    SDL_VirtualJoystickDesc pair;
    SDL_INIT_INTERFACE(&pair);
    pair.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    pair.vendor_id = 0x057e;
    pair.product_id = 0x2008;
    pair.name = "Joy-Con (L/R)";
    pair.naxes = SDL_GAMEPAD_AXIS_COUNT;
    pair.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    SDL_JoystickID combined = SDL_AttachVirtualJoystick(&pair);
    assert(combined);
    pump();
    mk8_controller_names(names);
    assert(!memcmp(names[0], u"Joy-Con (L/R)", sizeof(u"Joy-Con (L/R)")));
    assert(SDL_DetachVirtualJoystick(combined));
    pump();
    mk8_controller_names(names);
    assert(!memcmp(names, empty, sizeof names));
    check_keyboard_routing();
    SDL_Quit();
}
