#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum Mk8TipAction {
    MK8_TIP_CONFIRM, MK8_TIP_BACK, MK8_TIP_SWAP, MK8_TIP_CLEAR, MK8_TIP_CLEAR_ALL,
    MK8_TIP_UP, MK8_TIP_DOWN, MK8_TIP_LEFT, MK8_TIP_RIGHT, MK8_TIP_PLUS, MK8_TIP_COUNT
};
enum Mk8TipSource { MK8_TIP_KEYBOARD, MK8_TIP_NINTENDO, MK8_TIP_XBOX, MK8_TIP_PLAYSTATION, MK8_TIP_GENERIC, MK8_TIP_NONE };
struct Mk8ControlTips {
    enum Mk8TipSource source;
    char label[MK8_TIP_COUNT][40];
    bool remote, nunchuk, drift_chord;
    uint16_t guide[6];
};
struct Mk8AssistTips {
    enum Mk8TipSource source;
    bool remote;
    char label[4][40]; // Tilt, smart steering, auto-accelerate, map in native pane order.
};
void mk8_assist_tips(unsigned seat, struct Mk8AssistTips *out);
void mk8_control_tips(bool settings, struct Mk8ControlTips *out);
const char *mk8_prompt_label(unsigned index, bool *remote);

static inline unsigned mk8_remote_glyph(const char *label) {
    if(!strcmp(label,"C")) return 0xe04a;
    if(!strcmp(label,"Z")) return 0xe04b;
    static const char *const names[]={"A","B","Home","Plus","Minus","1","2"};
    for(unsigned i=0;i<sizeof names/sizeof *names;i++)
        if(!strcmp(names[i],label)) return 0xe042+i;
    return 0;
}
