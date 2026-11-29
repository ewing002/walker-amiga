/* Walker launcher: a small Win32 window to choose window / fullscreen, resolution, scaling filter and a few
 * options; saves them in walker.ini (next to the exe) and starts walker.exe. No dependencies besides Windows. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ID_WIN = 100, ID_FS, ID_WSIZE, ID_FSIZE, ID_FILTER, ID_SOUND, ID_SPEECH, ID_CHEAT, ID_START, ID_SAVE, ID_VOL, ID_MOUSE, ID_PADR, ID_PADL, ID_LOAD, ID_EFFECT, ID_SCAN, ID_CURVE, ID_AUTO, ID_KEY0 = 200 };

static HWND h_win, h_fs, h_wsize, h_fsize, h_filter, h_sound, h_speech, h_cheat, h_vol, h_mouse, h_vol_t, h_mouse_t, h_padr, h_padl, h_padr_t, h_padl_t, h_load, h_effect, h_scan, h_scan_t, h_curve, h_curve_t, h_auto, h_start;
/* keyboard bindings: ini key suffix, label; the values are SDL key names */
static const struct { const char *ini, *label; } keyact[6] = {
    { "key_fire", "Fire (left button)" }, { "key_lock", "Lock-on (right button)" }, { "key_up", "Move up" },
    { "key_down", "Move down" }, { "key_left", "Move left" }, { "key_right", "Move right" } };
static const char *keynames[] = { "", "Space", "Left Ctrl", "Right Ctrl", "Left Shift", "Right Shift", "Left Alt", "Return", "Tab",
    "Up", "Down", "Left", "Right", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R",
    "S", "T", "U", "V", "W", "X", "Y", "Z", "Keypad 0", "Keypad 1", "Keypad 2", "Keypad 3", "Keypad 4", "Keypad 5",
    "Keypad 6", "Keypad 7", "Keypad 8", "Keypad 9", NULL };
static HWND h_key[6];
static char dir[MAX_PATH], ini[MAX_PATH];
static int fsw[64], fsh[64], nfs;

static void ini_set(const char *k, int v)
{
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    WritePrivateProfileStringA("walker", k, b, ini);
}
static int ini_get(const char *k, int def) { return (int)GetPrivateProfileIntA("walker", k, def, ini); }
static void ini_set_str(const char *k, const char *v) { WritePrivateProfileStringA("walker", k, v, ini); }

/* Rule for all launchers: without mouse or keyboard input for the chosen time (default 10 s) the game
 * starts by itself. The countdown is shown on the Start button; real input cancels it (the user is
 * configuring). Input is the cursor moving more than 4 pixels or a key / mouse button held down, checked
 * every 100 ms after a 1 s grace period (the click or key release that started the launcher does not count). */
#define ID_TIMER 1
#define GRACE_TICKS 10
static const int auto_choices[] = { 0, 3, 5, 10, 15, 20, 30, 60 };      /* seconds, 0 = off */
#define N_AUTO (int)(sizeof auto_choices / sizeof auto_choices[0])
static int countdown, ticks, tick_in_second;
static POINT base_pos;

static int user_input(void)
{
    POINT p;
    if (GetCursorPos(&p) && (abs(p.x - base_pos.x) > 4 || abs(p.y - base_pos.y) > 4)) return 1;
    for (int vk = 1; vk < 255; vk++) if (GetAsyncKeyState(vk) & 0x8000) return 1;
    return 0;
}

static void show_countdown(void)
{
    char t[32];
    if (countdown > 0) snprintf(t, sizeof t, "Start (%d)", countdown); else snprintf(t, sizeof t, "Start");
    SetWindowTextA(h_start, t);
}

static int auto_selected(void)
{
    int i = (int)SendMessage(h_auto, CB_GETCURSEL, 0, 0);
    return i >= 0 && i < N_AUTO ? auto_choices[i] : 10;
}

static void enable_parts(void)
{
    int fs = SendMessage(h_fs, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(h_wsize, !fs);
    EnableWindow(h_fsize, fs);
    EnableWindow(h_scan, SendMessage(h_effect, CB_GETCURSEL, 0, 0) > 0);   /* scanline darkness: only with an effect */
    EnableWindow(h_curve, SendMessage(h_effect, CB_GETCURSEL, 0, 0) == 3);  /* curvature: only for CRT curved */
}

static void save_ini(void)
{
    int fs = SendMessage(h_fs, BM_GETCHECK, 0, 0) == BST_CHECKED;
    ini_set("fullscreen", fs);
    int w = (int)SendMessage(h_wsize, CB_GETCURSEL, 0, 0);
    ini_set("scale", w < 0 ? 0 : w);                       /* entry 0 = automatic, entry n = n-times */
    int f = (int)SendMessage(h_fsize, CB_GETCURSEL, 0, 0);
    ini_set("fs_width", f > 0 && f <= nfs ? fsw[f - 1] : 0);   /* entry 0 = desktop resolution */
    ini_set("fs_height", f > 0 && f <= nfs ? fsh[f - 1] : 0);
    int fl = (int)SendMessage(h_filter, CB_GETCURSEL, 0, 0);
    ini_set("filter", fl < 0 ? 0 : fl);
    int ef = (int)SendMessage(h_effect, CB_GETCURSEL, 0, 0);
    ini_set("effect", ef < 0 ? 0 : ef);
    ini_set("scanlines", (int)SendMessage(h_scan, TBM_GETPOS, 0, 0));
    ini_set("curve", (int)SendMessage(h_curve, TBM_GETPOS, 0, 0));
    ini_set("autostart", auto_selected());
    ini_set("sound", SendMessage(h_sound, BM_GETCHECK, 0, 0) == BST_CHECKED);
    ini_set("speech", SendMessage(h_speech, BM_GETCHECK, 0, 0) == BST_CHECKED);
    ini_set("cheat", SendMessage(h_cheat, BM_GETCHECK, 0, 0) == BST_CHECKED);
    ini_set("loadtime", SendMessage(h_load, BM_GETCHECK, 0, 0) == BST_CHECKED ? 250 : 0);
    ini_set("volume", (int)SendMessage(h_vol, TBM_GETPOS, 0, 0));
    ini_set("mouse", (int)SendMessage(h_mouse, TBM_GETPOS, 0, 0));
    ini_set("padright", (int)SendMessage(h_padr, TBM_GETPOS, 0, 0));
    ini_set("padleft", (int)SendMessage(h_padl, TBM_GETPOS, 0, 0));
    for (int k = 0; k < 6; k++) {
        int i = (int)SendMessage(h_key[k], CB_GETCURSEL, 0, 0);
        ini_set_str(keyact[k].ini, i > 0 ? keynames[i] : "");
    }
}

static void start_game(HWND parent)
{
    char exe[MAX_PATH + 16], cmd[MAX_PATH + 32];
    snprintf(exe, sizeof exe, "%swalker.exe", dir);
    snprintf(cmd, sizeof cmd, "\"%s\"", exe);
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        MessageBoxA(parent, "walker.exe was not found next to the launcher.", "Walker", MB_ICONERROR);
        return;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
}

static HWND label(HWND p, const char *t, int x, int y, int w)
{
    return CreateWindowA("STATIC", t, WS_CHILD | WS_VISIBLE, x, y, w, strlen(t) > 110 ? 50 : strlen(t) > 60 ? 34 : 18, p, NULL, NULL, NULL);
}
static HWND combo(HWND p, int id, int x, int y, int w)
{
    return CreateWindowA("COMBOBOX", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, x, y, w, 240, p, (HMENU)(INT_PTR)id, NULL, NULL);
}
static HWND check(HWND p, const char *t, int id, int x, int y, int w, DWORD style)
{
    return CreateWindowA("BUTTON", t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, x, y, w, 22, p, (HMENU)(INT_PTR)id, NULL, NULL);
}
static void add(HWND c, const char *t) { SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)t); }

static void fill_modes(void)
{
    DEVMODEA dm = { .dmSize = sizeof dm };
    for (int i = 0; EnumDisplaySettingsA(NULL, i, &dm) && nfs < 64; i++) {
        if (dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480 || dm.dmBitsPerPel < 24) continue;
        int dup = 0;
        for (int k = 0; k < nfs; k++) if (fsw[k] == (int)dm.dmPelsWidth && fsh[k] == (int)dm.dmPelsHeight) dup = 1;
        if (dup) continue;
        fsw[nfs] = (int)dm.dmPelsWidth; fsh[nfs] = (int)dm.dmPelsHeight; nfs++;
    }
    for (int a = 0; a < nfs; a++)          /* ascending */
        for (int b = a + 1; b < nfs; b++)
            if (fsw[b] < fsw[a] || (fsw[b] == fsw[a] && fsh[b] < fsh[a])) {
                int t = fsw[a]; fsw[a] = fsw[b]; fsw[b] = t; t = fsh[a]; fsh[a] = fsh[b]; fsh[b] = t;
            }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_WIN: case ID_FS: case ID_EFFECT: enable_parts(); return 0;
        case ID_AUTO: if (HIWORD(w) == CBN_SELCHANGE) ini_set("autostart", auto_selected()); return 0;
        case ID_START: save_ini(); start_game(h); DestroyWindow(h); return 0;
        case ID_SAVE: save_ini(); DestroyWindow(h); return 0;
        }
        break;
    case WM_TIMER:                                      /* every 100 ms */
        if (countdown > 0) {
            if (ticks < GRACE_TICKS) { ticks++; GetCursorPos(&base_pos); return 0; }
            if (!getenv("WALKER_LAUNCHER_TEST") && user_input()) { countdown = 0; KillTimer(h, ID_TIMER); show_countdown(); return 0; }
            if (++tick_in_second >= 10) {
                tick_in_second = 0;
                if (--countdown == 0) { KillTimer(h, ID_TIMER); save_ini(); start_game(h); DestroyWindow(h); return 0; }
                show_countdown();
            }
        }
        return 0;
    case WM_HSCROLL: {
        char b[16];
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_vol, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_vol_t, b);
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_mouse, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_mouse_t, b);
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_padr, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_padr_t, b);
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_padl, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_padl_t, b);
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_scan, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_scan_t, b);
        snprintf(b, sizeof b, "%d%%", (int)SendMessage(h_curve, TBM_GETPOS, 0, 0));
        SetWindowTextA(h_curve_t, b);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show)
{
    (void)hp; (void)cmd; (void)show;
    GetModuleFileNameA(NULL, dir, sizeof dir);
    char *sl = strrchr(dir, '\\');
    if (sl) sl[1] = 0;
    snprintf(ini, sizeof ini, "%swalker.ini", dir);
    fill_modes();

    InitCommonControls();
    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = proc; wc.hInstance = hi; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.lpszClassName = "WalkerLauncher";
    RegisterClassA(&wc);
    RECT r = { 0, 0, 380, 838 };
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    HWND h = CreateWindowA("WalkerLauncher", "Walker - launcher", WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                           (GetSystemMetrics(SM_CXSCREEN) - (r.right - r.left)) / 2, (GetSystemMetrics(SM_CYSCREEN) - (r.bottom - r.top)) / 2,
                           r.right - r.left, r.bottom - r.top, NULL, NULL, hi, NULL);

    label(h, "Display", 16, 12, 100);
    h_win = check(h, "Window", ID_WIN, 16, 32, 100, BS_AUTORADIOBUTTON | WS_GROUP);
    h_fs = check(h, "Fullscreen", ID_FS, 130, 32, 110, BS_AUTORADIOBUTTON);
    label(h, "Window size (sized for the level picture; menus are fitted into it)", 16, 64, 350);
    h_wsize = combo(h, ID_WSIZE, 16, 84, 348);
    add(h_wsize, "Automatic - the largest that fits the screen");
    for (int k = 1; k <= 8; k++) {
        char b[96];
        snprintf(b, sizeof b, "%dx  (window %d x %d, fixed for the whole game)", k, 311 * k, 216 * k);
        add(h_wsize, b);
    }
    label(h, "Fullscreen resolution", 16, 116, 350);
    h_fsize = combo(h, ID_FSIZE, 16, 136, 348);
    add(h_fsize, "Desktop resolution (borderless, instant switching)");
    for (int k = 0; k < nfs; k++) {
        char b[48];
        snprintf(b, sizeof b, "%d x %d", fsw[k], fsh[k]);
        add(h_fsize, b);
    }
    label(h, "Scaling filter", 16, 168, 350);
    h_filter = combo(h, ID_FILTER, 16, 188, 348);
    add(h_filter, "Sharp - whole-number scale, crisp pixels (black bars if it does not fit)");
    add(h_filter, "Bilinear - smooth, fills the window");
    add(h_filter, "Sharp bilinear - crisp pixel edges, smooth in between, fills the window");
    label(h, "Screen effect", 16, 220, 350);
    h_effect = combo(h, ID_EFFECT, 16, 240, 348);
    add(h_effect, "None");
    add(h_effect, "Scanlines");
    add(h_effect, "CRT - scanlines, shadow mask, glow");
    add(h_effect, "CRT curved - as above, on a curved screen with dark corners");
    label(h, "Scanline darkness", 16, 276, 150);
    h_scan = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 170, 272, 140, 26, h, (HMENU)(INT_PTR)ID_SCAN, NULL, NULL);
    SendMessage(h_scan, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
    h_scan_t = label(h, "60%", 318, 276, 50);
    label(h, "Screen curvature (CRT curved)", 16, 308, 150);
    h_curve = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 170, 304, 140, 26, h, (HMENU)(INT_PTR)ID_CURVE, NULL, NULL);
    SendMessage(h_curve, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
    h_curve_t = label(h, "50%", 318, 308, 50);
    h_sound = check(h, "Sound", ID_SOUND, 16, 340, 90, BS_AUTOCHECKBOX);
    h_speech = check(h, "Speech", ID_SPEECH, 130, 340, 90, BS_AUTOCHECKBOX);
    h_load = check(h, "Loading animation", ID_LOAD, 236, 340, 140, BS_AUTOCHECKBOX);
    h_cheat = check(h, "Cheats on (infinite lives, shield, no gun heat)", ID_CHEAT, 16, 364, 340, BS_AUTOCHECKBOX);
    label(h, "Volume", 16, 396, 80);
    h_vol = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 100, 392, 210, 26, h, (HMENU)(INT_PTR)ID_VOL, NULL, NULL);
    SendMessage(h_vol, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
    h_vol_t = label(h, "100%", 318, 396, 50);
    label(h, "Gunsight (mouse) speed", 16, 428, 150);
    h_mouse = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 170, 424, 140, 26, h, (HMENU)(INT_PTR)ID_MOUSE, NULL, NULL);
    SendMessage(h_mouse, TBM_SETRANGE, TRUE, MAKELONG(5, 300));
    h_mouse_t = label(h, "50%", 318, 428, 50);
    label(h, "Controller: right stick speed", 16, 464, 150);
    h_padr = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 170, 460, 140, 26, h, (HMENU)(INT_PTR)ID_PADR, NULL, NULL);
    SendMessage(h_padr, TBM_SETRANGE, TRUE, MAKELONG(20, 300));
    h_padr_t = label(h, "100%", 318, 464, 50);
    label(h, "Controller: left stick sensitivity", 16, 496, 150);
    h_padl = CreateWindowA(TRACKBAR_CLASSA, "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 170, 492, 140, 26, h, (HMENU)(INT_PTR)ID_PADL, NULL, NULL);
    SendMessage(h_padl, TBM_SETRANGE, TRUE, MAKELONG(10, 90));
    h_padl_t = label(h, "70%", 318, 496, 50);
    label(h, "Keyboard controls (optional; the mouse always works)", 16, 528, 350);
    for (int k = 0; k < 6; k++) {
        int x = 16 + (k % 2) * 180, y = 552 + (k / 2) * 52;
        label(h, keyact[k].label, x, y, 170);
        h_key[k] = combo(h, ID_KEY0 + k, x, y + 18, 168);
        for (int j = 0; keynames[j]; j++) add(h_key[k], j ? keynames[j] : "(none)");
    }
    label(h, "Auto-start after (no input)", 16, 724, 150);
    h_auto = combo(h, ID_AUTO, 170, 720, 140);
    for (int i = 0; i < N_AUTO; i++) {
        char t[24];
        if (auto_choices[i]) snprintf(t, sizeof t, "%d seconds", auto_choices[i]); else snprintf(t, sizeof t, "Off");
        add(h_auto, t);
    }
    h_start = check(h, "Start", ID_START, 16, 752, 110, BS_DEFPUSHBUTTON);
    check(h, "Save and close", ID_SAVE, 140, 752, 130, BS_PUSHBUTTON);
    label(h, "In game:  F6 save, F7 load, F8 filter, Shift+F8 effect, F9 cheats, F11 fullscreen, Ctrl+Up/Down volume, Ctrl+G mouse grab", 16, 788, 360);

    int fs = ini_get("fullscreen", 0);
    SendMessage(fs ? h_fs : h_win, BM_SETCHECK, BST_CHECKED, 0);
    int sc = ini_get("scale", 0);
    SendMessage(h_wsize, CB_SETCURSEL, sc < 0 || sc > 8 ? 0 : sc, 0);
    int fw = ini_get("fs_width", 0), fh = ini_get("fs_height", 0), sel = 0;
    for (int k = 0; k < nfs; k++) if (fsw[k] == fw && fsh[k] == fh) sel = k + 1;
    SendMessage(h_fsize, CB_SETCURSEL, sel, 0);
    SendMessage(h_filter, CB_SETCURSEL, ini_get("filter", 0) % 3, 0);
    { int ef = ini_get("effect", 0); SendMessage(h_effect, CB_SETCURSEL, ef < 0 || ef > 3 ? 0 : ef, 0); }
    SendMessage(h_scan, TBM_SETPOS, TRUE, ini_get("scanlines", 60));
    SendMessage(h_curve, TBM_SETPOS, TRUE, ini_get("curve", 50));
    SendMessage(h_sound, BM_SETCHECK, ini_get("sound", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(h_speech, BM_SETCHECK, ini_get("speech", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(h_load, BM_SETCHECK, ini_get("loadtime", 250) > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(h_cheat, BM_SETCHECK, ini_get("cheat", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(h_vol, TBM_SETPOS, TRUE, ini_get("volume", 100));
    SendMessage(h_mouse, TBM_SETPOS, TRUE, ini_get("mouse", 50));
    SendMessage(h_padr, TBM_SETPOS, TRUE, ini_get("padright", 100));
    SendMessage(h_padl, TBM_SETPOS, TRUE, ini_get("padleft", 70));
    SendMessage(h, WM_HSCROLL, 0, 0);
    for (int k = 0; k < 6; k++) {
        char v[40] = "";
        GetPrivateProfileStringA("walker", keyact[k].ini, "", v, sizeof v, ini);
        int sel = 0;
        for (int j = 1; keynames[j]; j++) if (!_stricmp(v, keynames[j])) sel = j;
        SendMessage(h_key[k], CB_SETCURSEL, sel, 0);
    }
    {
        int a = ini_get("autostart", 10), sel = 3;
        for (int i = 0; i < N_AUTO; i++) if (auto_choices[i] == a) sel = i;
        SendMessage(h_auto, CB_SETCURSEL, sel, 0);
        countdown = auto_choices[sel];
    }
    enable_parts();

    /* all child controls with the system's dialog font */
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) SendMessage(c, WM_SETFONT, (WPARAM)font, TRUE);

    GetCursorPos(&base_pos);
    show_countdown();
    if (countdown > 0) SetTimer(h, ID_TIMER, 100, NULL);
    {   /* come to the front even when started from another program */
        keybd_event(VK_MENU, 0, 0, 0);
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(h);
    }

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessage(h, &msg)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    }
    return 0;
}
