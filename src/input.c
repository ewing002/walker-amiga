/* Input: PC keyboard -> Amiga keyboard (raw key codes by physical key position), mouse -> port 1
 * (gunsight; left button = fire, right button = lock-on), game controller -> port 2 joystick.
 * Scripted presses (--press frame:key[:frames]) are used for automated tests. */
#include <SDL2/SDL.h>
#include "rt/rt.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

extern uint8_t cia_fire;
extern uint16_t joy0dat, joy1dat;
extern uint8_t pot_buttons;
void hw_key_event(int raw, int down);

static int captured;
/* keyboard bindings (walker.ini key_*=<SDL key name>): a PC key that acts as a mouse button or joystick direction */
enum { B_FIRE, B_LOCK, B_UP, B_DOWN, B_LEFT, B_RIGHT, B_N };
static SDL_Scancode bound[B_N];
static int bind_down[B_N];
void input_bind(const char *action, const char *keyname)
{
    static const char *names[B_N] = { "fire", "lock", "up", "down", "left", "right" };
    for (int k = 0; k < B_N; k++)
        if (!strcmp(action, names[k])) bound[k] = keyname && *keyname ? SDL_GetScancodeFromName(keyname) : SDL_SCANCODE_UNKNOWN;
}
static double mouse_speed = 1.0, acc_x, acc_y;
static SDL_GameController *pad;
static int pad_dirs;                 /* port 2 directions from every source (d-pad, left stick, bound keys) */
static int pad_btn_dirs, pad_stick_dirs, key_dirs;
static int pad_fire_now, pad_lock_now;   /* controller fire / lock-on as last applied */
int pad_deadzone = 20, pad_right_pct = 100, pad_left_sens = 70;   /* walker.ini deadzone= padright= padleft= */               /* percent of the stick's range (walker.ini deadzone=) */

static int amiga_key(SDL_Scancode sc)
{
    static const struct { SDL_Scancode sc; int raw; } map[] = {
        { SDL_SCANCODE_GRAVE, 0x00 }, { SDL_SCANCODE_1, 0x01 }, { SDL_SCANCODE_2, 0x02 }, { SDL_SCANCODE_3, 0x03 },
        { SDL_SCANCODE_4, 0x04 }, { SDL_SCANCODE_5, 0x05 }, { SDL_SCANCODE_6, 0x06 }, { SDL_SCANCODE_7, 0x07 },
        { SDL_SCANCODE_8, 0x08 }, { SDL_SCANCODE_9, 0x09 }, { SDL_SCANCODE_0, 0x0A }, { SDL_SCANCODE_MINUS, 0x0B },
        { SDL_SCANCODE_EQUALS, 0x0C }, { SDL_SCANCODE_BACKSLASH, 0x0D }, { SDL_SCANCODE_KP_0, 0x0F },
        { SDL_SCANCODE_Q, 0x10 }, { SDL_SCANCODE_W, 0x11 }, { SDL_SCANCODE_E, 0x12 }, { SDL_SCANCODE_R, 0x13 },
        { SDL_SCANCODE_T, 0x14 }, { SDL_SCANCODE_Y, 0x15 }, { SDL_SCANCODE_U, 0x16 }, { SDL_SCANCODE_I, 0x17 },
        { SDL_SCANCODE_O, 0x18 }, { SDL_SCANCODE_P, 0x19 }, { SDL_SCANCODE_LEFTBRACKET, 0x1A },
        { SDL_SCANCODE_RIGHTBRACKET, 0x1B }, { SDL_SCANCODE_KP_1, 0x1D }, { SDL_SCANCODE_KP_2, 0x1E },
        { SDL_SCANCODE_KP_3, 0x1F }, { SDL_SCANCODE_A, 0x20 }, { SDL_SCANCODE_S, 0x21 }, { SDL_SCANCODE_D, 0x22 },
        { SDL_SCANCODE_F, 0x23 }, { SDL_SCANCODE_G, 0x24 }, { SDL_SCANCODE_H, 0x25 }, { SDL_SCANCODE_J, 0x26 },
        { SDL_SCANCODE_K, 0x27 }, { SDL_SCANCODE_L, 0x28 }, { SDL_SCANCODE_SEMICOLON, 0x29 },
        { SDL_SCANCODE_APOSTROPHE, 0x2A }, { SDL_SCANCODE_KP_4, 0x2D }, { SDL_SCANCODE_KP_5, 0x2E },
        { SDL_SCANCODE_KP_6, 0x2F }, { SDL_SCANCODE_NONUSBACKSLASH, 0x30 }, { SDL_SCANCODE_Z, 0x31 },
        { SDL_SCANCODE_X, 0x32 }, { SDL_SCANCODE_C, 0x33 }, { SDL_SCANCODE_V, 0x34 }, { SDL_SCANCODE_B, 0x35 },
        { SDL_SCANCODE_N, 0x36 }, { SDL_SCANCODE_M, 0x37 }, { SDL_SCANCODE_COMMA, 0x38 }, { SDL_SCANCODE_PERIOD, 0x39 },
        { SDL_SCANCODE_SLASH, 0x3A }, { SDL_SCANCODE_KP_PERIOD, 0x3C }, { SDL_SCANCODE_KP_7, 0x3D },
        { SDL_SCANCODE_KP_8, 0x3E }, { SDL_SCANCODE_KP_9, 0x3F }, { SDL_SCANCODE_SPACE, 0x40 },
        { SDL_SCANCODE_BACKSPACE, 0x41 }, { SDL_SCANCODE_TAB, 0x42 }, { SDL_SCANCODE_KP_ENTER, 0x43 },
        { SDL_SCANCODE_RETURN, 0x44 }, { SDL_SCANCODE_ESCAPE, 0x45 }, { SDL_SCANCODE_DELETE, 0x46 },
        { SDL_SCANCODE_KP_MINUS, 0x4A }, { SDL_SCANCODE_UP, 0x4C }, { SDL_SCANCODE_DOWN, 0x4D },
        { SDL_SCANCODE_RIGHT, 0x4E }, { SDL_SCANCODE_LEFT, 0x4F }, { SDL_SCANCODE_F1, 0x50 }, { SDL_SCANCODE_F2, 0x51 },
        { SDL_SCANCODE_F3, 0x52 }, { SDL_SCANCODE_F4, 0x53 }, { SDL_SCANCODE_F5, 0x54 }, { SDL_SCANCODE_F6, 0x55 },
        { SDL_SCANCODE_F7, 0x56 }, { SDL_SCANCODE_F8, 0x57 }, { SDL_SCANCODE_F9, 0x58 }, { SDL_SCANCODE_F10, 0x59 },
        { SDL_SCANCODE_KP_DIVIDE, 0x5C }, { SDL_SCANCODE_KP_MULTIPLY, 0x5D }, { SDL_SCANCODE_KP_PLUS, 0x5E },
        { SDL_SCANCODE_INSERT, 0x5F }, { SDL_SCANCODE_LSHIFT, 0x60 }, { SDL_SCANCODE_RSHIFT, 0x61 },
        { SDL_SCANCODE_CAPSLOCK, 0x62 }, { SDL_SCANCODE_LCTRL, 0x63 }, { SDL_SCANCODE_LALT, 0x64 },
        { SDL_SCANCODE_RALT, 0x65 }, { SDL_SCANCODE_LGUI, 0x66 }, { SDL_SCANCODE_RGUI, 0x67 },
    };
    for (size_t k = 0; k < sizeof map / sizeof map[0]; k++)
        if (map[k].sc == sc) return map[k].raw;
    return -1;
}

static void set_capture(int on)
{
    captured = on;
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
}

static void mouse_move(double dx, double dy)
{
    acc_x += dx * mouse_speed; acc_y += dy * mouse_speed;
    int ix = (int)acc_x, iy = (int)acc_y;
    acc_x -= ix; acc_y -= iy;
    uint8_t x = (uint8_t)((joy0dat & 0xFF) + ix), y = (uint8_t)((joy0dat >> 8) + iy);
    joy0dat = (uint16_t)((y << 8) | x);
}

static void set_port2(int dirs)   /* bit0 up, bit1 down, bit2 left, bit3 right */
{
    int up = dirs & 1, down = (dirs >> 1) & 1, left = (dirs >> 2) & 1, right = (dirs >> 3) & 1;
    joy1dat = (uint16_t)((right << 1) | ((down ^ right) << 0) | (left << 9) | ((up ^ left) << 8));
}

/* ---------------------------------------------------------------- scripted presses */
typedef struct { int frame, len, what; } press_t;      /* what: raw key, or 0x100 LMB, 0x101 RMB, 0x102 fire2 */
static press_t presses[4096];
static int npress;

int input_add_press(const char *spec)
{
    char name[32] = "";
    int frame = 0, len = 3;
    if (sscanf(spec, "%d:%31[^:]:%d", &frame, name, &len) < 2) return 0;
    int what = -1;
    if (!strcmp(name, "LMB")) what = 0x100;
    else if (!strcmp(name, "RMB")) what = 0x101;
    else if (!strcmp(name, "FIRE2")) what = 0x102;
    else if ((name[0] == 'F' || name[0] == 'f') && name[1]) what = 0x50 + atoi(name + 1) - 1;
    else if (!strcmp(name, "SPACE")) what = 0x40;
    else if (!strcmp(name, "RETURN")) what = 0x44;
    else if (!strcmp(name, "ESC")) what = 0x45;
    else if (!strcmp(name, "LEFT")) what = 0x4F;
    else if (!strcmp(name, "RIGHT")) what = 0x4E;
    else if (!strncmp(name, "0x", 2)) what = (int)strtol(name, NULL, 16);
    if (what < 0 || npress >= 4096) return 0;
    presses[npress].frame = frame; presses[npress].len = len; presses[npress].what = what;
    npress++;
    return 1;
}

static void press_apply(int what, int down)
{
    if (what == 0x100) { if (down) cia_fire |= 0x40; else cia_fire &= ~0x40; }
    else if (what == 0x101) { if (down) pot_buttons |= 1; else pot_buttons &= ~1; }
    else if (what == 0x102) { if (down) cia_fire |= 0x80; else cia_fire &= ~0x80; }
    else hw_key_event(what, down);
}

/* scripted mouse motion: --move frame:dx:dy:frames  (dx/dy in Amiga mouse counts per frame) */
typedef struct { int frame, len, dx, dy; } move_t;
static move_t moves[4096];
static int nmoves;

int input_add_move(const char *spec)
{
    move_t m = { 0, 1, 0, 0 };
    if (sscanf(spec, "%d:%d:%d:%d", &m.frame, &m.dx, &m.dy, &m.len) < 3 || nmoves >= 4096) return 0;
    moves[nmoves++] = m;
    return 1;
}

/* controller sticks and fire buttons, polled once per frame: left stick = joystick directions, right stick =
 * gunsight (like the mouse), A / X / right trigger = fire (left mouse button), B / left trigger / shoulders = lock-on */
static void pad_poll(void)
{
    if (!pad) return;
    int dz = pad_deadzone * 327;            /* 32767 * percent / 100 */
    int lx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    int rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX), ry = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
    int dirs = 0, th = (100 - pad_left_sens) * 327;      /* left stick: switching point of the digital directions */
    if (th < 3000) th = 3000;
    if (ly < -th) dirs |= 1; if (ly > th) dirs |= 2; if (lx < -th) dirs |= 4; if (lx > th) dirs |= 8;
    if (dirs != pad_stick_dirs) { pad_stick_dirs = dirs; set_port2(key_dirs | pad_btn_dirs | pad_stick_dirs); }
    /* gunsight: speed grows with the deflection beyond the dead zone; at full deflection about 24 mouse counts per frame */
    double fx = 0, fy = 0;
    if (abs(rx) > dz) fx = (rx > 0 ? rx - dz : rx + dz) / (32767.0 - dz);
    if (abs(ry) > dz) fy = (ry > 0 ? ry - dz : ry + dz) / (32767.0 - dz);
    if (fx != 0 || fy != 0) mouse_move(fx * fabs(fx) * 48.0 * pad_right_pct / 100.0, fy * fabs(fy) * 48.0 * pad_right_pct / 100.0);   /* mouse_move scales by the mouse speed */
    int fire = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) || SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X) ||
               SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000;
    int lock = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B) || SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) ||
               SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) || SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000;
    if (fire != pad_fire_now) { pad_fire_now = fire; press_apply(0x100, fire); }
    if (lock != pad_lock_now) { pad_lock_now = lock; press_apply(0x101, lock); }
}

void input_frame(int frame)
{
    pad_poll();
    for (int k = 0; k < npress; k++) {
        if (presses[k].frame == frame) press_apply(presses[k].what, 1);
        if (presses[k].frame + presses[k].len == frame) press_apply(presses[k].what, 0);
    }
    for (int k = 0; k < nmoves; k++)
        if (frame >= moves[k].frame && frame < moves[k].frame + moves[k].len) {
            uint8_t x = (uint8_t)((joy0dat & 0xFF) + moves[k].dx), y = (uint8_t)((joy0dat >> 8) + moves[k].dy);
            joy0dat = (uint16_t)((y << 8) | x);
        }
}

/* ---------------------------------------------------------------- live input */
void input_init(double speed)
{
    mouse_speed = speed;
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i) && (pad = SDL_GameControllerOpen(i))) break;
}

/* returns 1 if the event was consumed */
int input_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_KEYDOWN: case SDL_KEYUP: {
        if (e->key.repeat) return 1;
        if (e->key.keysym.scancode == SDL_SCANCODE_G && (e->key.keysym.mod & KMOD_CTRL)) {   /* Ctrl+G: release / grab the mouse */
            if (e->type == SDL_KEYDOWN) set_capture(!captured);
            return 1;
        }
        for (int k = 0; k < B_N; k++) {
            if (bound[k] == SDL_SCANCODE_UNKNOWN || e->key.keysym.scancode != bound[k]) continue;
            int down = e->type == SDL_KEYDOWN;
            bind_down[k] = down;
            if (k == B_FIRE) press_apply(0x100, down);
            else if (k == B_LOCK) press_apply(0x101, down);
            else {
                int bit = k == B_UP ? 1 : k == B_DOWN ? 2 : k == B_LEFT ? 4 : 8;
                key_dirs = down ? (key_dirs | bit) : (key_dirs & ~bit);
                set_port2(key_dirs | pad_btn_dirs | pad_stick_dirs);
            }
            return 1;
        }
        int raw = amiga_key(e->key.keysym.scancode);
        if (raw >= 0) hw_key_event(raw, e->type == SDL_KEYDOWN);
        return raw >= 0;
    }
    case SDL_MOUSEMOTION:
        if (captured) mouse_move(e->motion.xrel, e->motion.yrel);
        return 1;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
        int down = e->type == SDL_MOUSEBUTTONDOWN;
        if (!captured) { if (down) set_capture(1); return 1; }   /* first click grabs the mouse */
        if (e->button.button == SDL_BUTTON_LEFT) press_apply(0x100, down);
        if (e->button.button == SDL_BUTTON_RIGHT) press_apply(0x101, down);
        return 1;
    }
    case SDL_WINDOWEVENT:
        if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST && captured) set_capture(0);
        return 0;
    case SDL_CONTROLLERDEVICEADDED:
        if (!pad) pad = SDL_GameControllerOpen(e->cdevice.which);
        return 1;
    case SDL_CONTROLLERDEVICEREMOVED:       /* unplugged: let go of everything it held, pick up another if there is one */
        if (pad && e->cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
            SDL_GameControllerClose(pad); pad = NULL;
            pad_btn_dirs = pad_stick_dirs = 0; set_port2(key_dirs);
            if (pad_fire_now) press_apply(0x100, 0);
            if (pad_lock_now) press_apply(0x101, 0);
            pad_fire_now = pad_lock_now = 0;
            for (int i = 0; i < SDL_NumJoysticks() && !pad; i++)
                if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i);
        }
        return 1;
    case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP: {
        int down = e->type == SDL_CONTROLLERBUTTONDOWN, bit = 0;
        switch (e->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: bit = 1; break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: bit = 2; break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: bit = 4; break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: bit = 8; break;
        case SDL_CONTROLLER_BUTTON_Y: press_apply(0x102, down); return 1;                /* the port 2 joystick button */
        case SDL_CONTROLLER_BUTTON_START: hw_key_event(0x44, down); return 1;            /* Return: "press fire" screens */
        case SDL_CONTROLLER_BUTTON_BACK: hw_key_event(0x45, down); return 1;            /* Esc */
        default: return 1;           /* A/X/B and the shoulder buttons are polled in input_frame */
        }
        pad_btn_dirs = down ? (pad_btn_dirs | bit) : (pad_btn_dirs & ~bit);
        set_port2(key_dirs | pad_btn_dirs | pad_stick_dirs);
        return 1;
    }
    default:
        return 0;
    }
}
