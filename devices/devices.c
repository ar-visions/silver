// desktop hosts: Win32 on windows, xcb on linux. apple lives in platform.mm
#define _GNU_SOURCE   // clock_gettime, strdup, usleep under -std=c99
#include "host.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if defined(__APPLE__)
/* see devices.mm */
#elif defined(_WIN32)
// ================================================================ windows
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <xinput.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

// the sdk declares these EXTERN_C and defines them in no lib of its
// own, so initguid alone emits nothing: name them here
DEFINE_GUID(CLSID_MMDeviceEnumerator, 0xbcde0395, 0xe52f, 0x467c,
    0x8e,0x3d, 0xc4,0x57,0x92,0x91,0x69,0x2e);
DEFINE_GUID(IID_IMMDeviceEnumerator,  0xa95664d2, 0x9614, 0x4f35,
    0xa7,0x46, 0xde,0x8d,0xb6,0x36,0x17,0xe6);
DEFINE_GUID(IID_IAudioClient,         0x1cb9ad4c, 0xdbfa, 0x4c32,
    0xb1,0x78, 0xc2,0xf5,0x68,0xa7,0x03,0xb2);
DEFINE_GUID(IID_IAudioCaptureClient,  0xc8adbd64, 0xe71e, 0x48a0,
    0xa4,0xde, 0x18,0x5c,0x39,0x5c,0xd3,0x17);

struct platform_window {
    platform_key_fn    on_key;
    platform_char_fn   on_char;
    platform_mouse_fn  on_mouse;
    platform_cursor_fn on_cursor;
    platform_enter_fn  on_enter;
    platform_scroll_fn on_scroll;
    platform_drop_fn   on_drop;
    platform_size_fn   on_size;
    platform_touch_fn  on_touch;
    platform_focus_fn  on_focus;
    void*              user;
    char               keys[PLATFORM_KEY_LAST + 1];
    int                mods;
    bool               should_close;
    bool               fullscreen;
    bool               tracking;
    bool               locked;
    int                aspect_num, aspect_den;
    char*              clip;
    HWND               hwnd;
    HCURSOR            cursor;
    DWORD              saved_style;
    RECT               saved_rect;
    WCHAR              high_surrogate;
};

static double g_freq, g_t0;

const char* platform_surface_extension(void) { return "VK_KHR_win32_surface"; }
int platform_is_kms(void) { return 0; }
int platform_kms_scanout_buffer(int* w, int* h, int* stride) { return -1; }
int platform_kms_open(int minor) { return -1; }
float platform_kms_density(int minor) { return 0.0f; }
int platform_kms_add_fb(int fd, int w, int h, int pitch) { return -1; }
void platform_kms_clear_fbs(void) {}
int platform_kms_back(void) { return -1; }
void platform_kms_wait(void) {}
void platform_kms_flip(int slot) {}
void platform_screen_power(int on) {}
int  platform_screen_dark(void) { return 0; }
int  platform_sleep(void) { return 0; }
int  platform_battery_draw(float* amps, float* volts) { return 0; }
void platform_kms_cursor_image(const uint32_t* argb, int w, int h, int hx, int hy) {}
void platform_cursor_ease(float amount) {}
void platform_key_repeat(int delay_ms, int rate) {}
int  platform_kms_mode_count(void) { return 0; }
int  platform_kms_mode_info(int i, int* w, int* h, int* hz) { return 0; }
int  platform_kms_mode_current(void) { return -1; }
int  platform_kms_set_mode(int i) { return 0; }
void platform_window_present_dmabuf(int fd, int w, int h, int stride, uint32_t fourcc) {}

double platform_time(void) {
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / g_freq - g_t0;
}

static int mods_now(void) {
    int m = 0;
    if (GetKeyState(VK_SHIFT)   & 0x8000) m |= PLATFORM_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= PLATFORM_MOD_CONTROL;
    if (GetKeyState(VK_MENU)    & 0x8000) m |= PLATFORM_MOD_ALT;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) m |= PLATFORM_MOD_SUPER;
    return m;
}

static int vk_to_key(WPARAM vk, LPARAM lp) {
    bool ext = (lp >> 24) & 1;
    UINT sc  = (lp >> 16) & 0xff;
    if (vk >= 'A' && vk <= 'Z') return (int)vk;
    if (vk >= '0' && vk <= '9') return (int)vk;
    if (vk >= VK_F1 && vk <= VK_F12) return PLATFORM_KEY_F1 + (int)(vk - VK_F1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return PLATFORM_KEY_KP_0 + (int)(vk - VK_NUMPAD0);
    switch (vk) {
        case VK_SPACE:      return PLATFORM_KEY_SPACE;
        case VK_OEM_7:      return PLATFORM_KEY_APOSTROPHE;
        case VK_OEM_COMMA:  return PLATFORM_KEY_COMMA;
        case VK_OEM_MINUS:  return PLATFORM_KEY_MINUS;
        case VK_OEM_PERIOD: return PLATFORM_KEY_PERIOD;
        case VK_OEM_2:      return PLATFORM_KEY_SLASH;
        case VK_OEM_1:      return PLATFORM_KEY_SEMICOLON;
        case VK_OEM_PLUS:   return PLATFORM_KEY_EQUAL;
        case VK_OEM_4:      return PLATFORM_KEY_LEFT_BRACKET;
        case VK_OEM_5:      return PLATFORM_KEY_BACKSLASH;
        case VK_OEM_6:      return PLATFORM_KEY_RIGHT_BRACKET;
        case VK_OEM_3:      return PLATFORM_KEY_GRAVE_ACCENT;
        case VK_ESCAPE:     return PLATFORM_KEY_ESCAPE;
        case VK_RETURN:     return ext ? PLATFORM_KEY_KP_ENTER : PLATFORM_KEY_ENTER;
        case VK_TAB:        return PLATFORM_KEY_TAB;
        case VK_BACK:       return PLATFORM_KEY_BACKSPACE;
        case VK_INSERT:     return PLATFORM_KEY_INSERT;
        case VK_DELETE:     return PLATFORM_KEY_DELETE;
        case VK_RIGHT:      return PLATFORM_KEY_RIGHT;
        case VK_LEFT:       return PLATFORM_KEY_LEFT;
        case VK_DOWN:       return PLATFORM_KEY_DOWN;
        case VK_UP:         return PLATFORM_KEY_UP;
        case VK_PRIOR:      return PLATFORM_KEY_PAGE_UP;
        case VK_NEXT:       return PLATFORM_KEY_PAGE_DOWN;
        case VK_HOME:       return PLATFORM_KEY_HOME;
        case VK_END:        return PLATFORM_KEY_END;
        case VK_CAPITAL:    return PLATFORM_KEY_CAPS_LOCK;
        case VK_SCROLL:     return PLATFORM_KEY_SCROLL_LOCK;
        case VK_NUMLOCK:    return PLATFORM_KEY_NUM_LOCK;
        case VK_SNAPSHOT:   return PLATFORM_KEY_PRINT_SCREEN;
        case VK_PAUSE:      return PLATFORM_KEY_PAUSE;
        case VK_DECIMAL:    return PLATFORM_KEY_KP_DECIMAL;
        case VK_DIVIDE:     return PLATFORM_KEY_KP_DIVIDE;
        case VK_MULTIPLY:   return PLATFORM_KEY_KP_MULTIPLY;
        case VK_SUBTRACT:   return PLATFORM_KEY_KP_SUBTRACT;
        case VK_ADD:        return PLATFORM_KEY_KP_ADD;
        case VK_SHIFT:      return MapVirtualKeyW(sc, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? PLATFORM_KEY_RIGHT_SHIFT : PLATFORM_KEY_LEFT_SHIFT;
        case VK_CONTROL:    return ext ? PLATFORM_KEY_RIGHT_CONTROL : PLATFORM_KEY_LEFT_CONTROL;
        case VK_MENU:       return ext ? PLATFORM_KEY_RIGHT_ALT : PLATFORM_KEY_LEFT_ALT;
        case VK_LWIN:       return PLATFORM_KEY_LEFT_SUPER;
        case VK_RWIN:       return PLATFORM_KEY_RIGHT_SUPER;
        case VK_APPS:       return PLATFORM_KEY_MENU;
    }
    return 0;
}

static void key_event(platform_window* w, int key, int scan, int action, int mods) {
    if (key < 0 || key > PLATFORM_KEY_LAST) key = 0;
    if (key) w->keys[key] = action != PLATFORM_RELEASE;
    w->mods = mods;
    if (w->on_key) w->on_key(w, key, scan, action, mods);
}

static void mouse_button_event(platform_window* w, int b, int action) {
    if (action == PLATFORM_PRESS) SetCapture(w->hwnd); else ReleaseCapture();
    w->mods = mods_now();
    if (w->on_mouse) w->on_mouse(w, b, action, w->mods);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    platform_window* w = (platform_window*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!w) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_CLOSE: w->should_close = true; return 0;
        case WM_SIZE: {
            if (wp == SIZE_MINIMIZED) return 0;
            if (w->on_size) w->on_size(w, LOWORD(lp), HIWORD(lp));
            return 0;
        }
        case WM_SETFOCUS:  if (w->on_focus) w->on_focus(w, 1); return 0;
        case WM_KILLFOCUS:
            memset(w->keys, 0, sizeof(w->keys)); w->mods = 0;
            if (w->on_focus) w->on_focus(w, 0);
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) { SetCursor(w->cursor ? w->cursor : LoadCursorW(NULL, IDC_ARROW)); return TRUE; }
            break;
        case WM_MOUSEMOVE: {
            if (!w->tracking) {
                TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
                TrackMouseEvent(&t);
                w->tracking = true;
                if (w->on_enter) w->on_enter(w, 1);
            }
            if (w->on_cursor) w->on_cursor(w, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        }
        case WM_MOUSELEAVE: w->tracking = false; if (w->on_enter) w->on_enter(w, 0); return 0;
        case WM_LBUTTONDOWN: mouse_button_event(w, PLATFORM_MOUSE_LEFT,   PLATFORM_PRESS);   return 0;
        case WM_LBUTTONUP:   mouse_button_event(w, PLATFORM_MOUSE_LEFT,   PLATFORM_RELEASE); return 0;
        case WM_RBUTTONDOWN: mouse_button_event(w, PLATFORM_MOUSE_RIGHT,  PLATFORM_PRESS);   return 0;
        case WM_RBUTTONUP:   mouse_button_event(w, PLATFORM_MOUSE_RIGHT,  PLATFORM_RELEASE); return 0;
        case WM_MBUTTONDOWN: mouse_button_event(w, PLATFORM_MOUSE_MIDDLE, PLATFORM_PRESS);   return 0;
        case WM_MBUTTONUP:   mouse_button_event(w, PLATFORM_MOUSE_MIDDLE, PLATFORM_RELEASE); return 0;
        case WM_XBUTTONDOWN: mouse_button_event(w, 2 + GET_XBUTTON_WPARAM(wp), PLATFORM_PRESS);   return TRUE;
        case WM_XBUTTONUP:   mouse_button_event(w, 2 + GET_XBUTTON_WPARAM(wp), PLATFORM_RELEASE); return TRUE;
        case WM_MOUSEWHEEL:
            w->mods = mods_now();
            if (w->on_scroll) w->on_scroll(w, 0, (double)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA);
            return 0;
        case WM_MOUSEHWHEEL:
            w->mods = mods_now();
            if (w->on_scroll) w->on_scroll(w, -(double)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0);
            return 0;
        case WM_KEYDOWN: case WM_SYSKEYDOWN: {
            int key = vk_to_key(wp, lp);
            int action = (lp & (1 << 30)) ? PLATFORM_REPEAT : PLATFORM_PRESS;
            key_event(w, key, (lp >> 16) & 0x1ff, action, mods_now());
            if (msg == WM_SYSKEYDOWN && wp != VK_F10) break;
            return 0;
        }
        case WM_KEYUP: case WM_SYSKEYUP: {
            int key = vk_to_key(wp, lp);
            key_event(w, key, (lp >> 16) & 0x1ff, PLATFORM_RELEASE, mods_now());
            // a shift release for the other side never arrives while both are down
            if (wp == VK_SHIFT) {
                if (!(GetKeyState(VK_LSHIFT) & 0x8000) && w->keys[PLATFORM_KEY_LEFT_SHIFT])
                    key_event(w, PLATFORM_KEY_LEFT_SHIFT, 0, PLATFORM_RELEASE, mods_now());
                if (!(GetKeyState(VK_RSHIFT) & 0x8000) && w->keys[PLATFORM_KEY_RIGHT_SHIFT])
                    key_event(w, PLATFORM_KEY_RIGHT_SHIFT, 0, PLATFORM_RELEASE, mods_now());
            }
            if (msg == WM_SYSKEYUP) break;
            return 0;
        }
        case WM_CHAR: case WM_SYSCHAR: {
            WCHAR c = (WCHAR)wp;
            uint32_t cp;
            if (c >= 0xD800 && c <= 0xDBFF) { w->high_surrogate = c; return 0; }
            if (c >= 0xDC00 && c <= 0xDFFF && w->high_surrogate)
                cp = 0x10000 + ((w->high_surrogate - 0xD800) << 10) + (c - 0xDC00);
            else cp = c;
            w->high_surrogate = 0;
            if (cp >= 0x20 && cp != 0x7F && w->on_char) w->on_char(w, cp);
            if (msg == WM_SYSCHAR) break;
            return 0;
        }
        case WM_DROPFILES: {
            HDROP d = (HDROP)wp;
            int n = DragQueryFileW(d, 0xFFFFFFFF, NULL, 0);
            const char** paths = calloc(n, sizeof(char*));
            for (int i = 0; i < n; i++) {
                WCHAR wb[MAX_PATH];
                DragQueryFileW(d, i, wb, MAX_PATH);
                int len = WideCharToMultiByte(CP_UTF8, 0, wb, -1, NULL, 0, NULL, NULL);
                char* s = malloc(len);
                WideCharToMultiByte(CP_UTF8, 0, wb, -1, s, len, NULL, NULL);
                paths[i] = s;
            }
            DragFinish(d);
            if (w->on_drop && n) w->on_drop(w, n, paths);
            for (int i = 0; i < n; i++) free((void*)paths[i]);
            free(paths);
            return 0;
        }
        case WM_SIZING: {
            if (w->aspect_num <= 0 || w->aspect_den <= 0) break;
            RECT* r = (RECT*)lp;
            double ratio = (double)w->aspect_num / w->aspect_den;
            int cw = r->right - r->left, ch = r->bottom - r->top;
            if (wp == WMSZ_LEFT || wp == WMSZ_RIGHT) r->bottom = r->top + (int)(cw / ratio);
            else r->right = r->left + (int)(ch * ratio);
            return TRUE;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool platform_init(void) {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    g_freq = (double)f.QuadPart;
    g_t0 = 0; g_t0 = platform_time();
    SetProcessDPIAware();
    WNDCLASSW wc = {0};
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc   = wnd_proc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"platform_window";
    RegisterClassW(&wc);
    return true;
}

void platform_terminate(void) {}

int platform_run(platform_loop_fn loop, void* ctx) {
    while (loop(ctx)) {}
    return 0;
}

void platform_poll(void) {
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static WCHAR* to_wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, NULL, 0);
    WCHAR* r = malloc(n * sizeof(WCHAR));
    MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, r, n);
    return r;
}

platform_window* platform_window_create(int width, int height, const char* title, bool visible) {
    platform_window* w = calloc(1, sizeof(platform_window));
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT r = { 0, 0, width, height };
    AdjustWindowRect(&r, style, FALSE);
    WCHAR* wt = to_wide(title);
    w->hwnd = CreateWindowW(L"platform_window", wt, style, CW_USEDEFAULT, CW_USEDEFAULT,
        r.right - r.left, r.bottom - r.top, NULL, NULL, GetModuleHandleW(NULL), NULL);
    free(wt);
    SetWindowLongPtrW(w->hwnd, GWLP_USERDATA, (LONG_PTR)w);
    DragAcceptFiles(w->hwnd, TRUE);
    if (visible) platform_window_show(w);
    return w;
}

void platform_window_destroy(platform_window* w) {
    if (!w) return;
    DestroyWindow(w->hwnd);
    free(w->clip);
    free(w);
}

void platform_window_show(platform_window* w) { ShowWindow(w->hwnd, SW_SHOW); SetForegroundWindow(w->hwnd); }
void platform_window_raise(platform_window* w) { SetForegroundWindow(w->hwnd); }
void platform_window_hide(platform_window* w) { ShowWindow(w->hwnd, SW_HIDE); }
int  platform_window_refresh_hz(platform_window* w) { return 60; }
void platform_window_presented(platform_window* w, int pw, int ph) {}
void platform_screen_rect(platform_window* w, int* x, int* y, int* width, int* height) {
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    *x = mi.rcMonitor.left; *y = mi.rcMonitor.top;
    *width = mi.rcMonitor.right - mi.rcMonitor.left;
    *height = mi.rcMonitor.bottom - mi.rcMonitor.top;
}

void platform_window_set_title(platform_window* w, const char* t) {
    WCHAR* wt = to_wide(t); SetWindowTextW(w->hwnd, wt); free(wt);
}

void platform_window_set_resizable(platform_window* w, bool on) {
    LONG_PTR st = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    LONG_PTR fl = WS_THICKFRAME | WS_MAXIMIZEBOX;
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, on ? (st | fl) : (st & ~fl));
    SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

void platform_window_set_size(platform_window* w, int width, int height) {
    RECT r = { 0, 0, width, height };
    AdjustWindowRect(&r, GetWindowLongW(w->hwnd, GWL_STYLE), FALSE);
    SetWindowPos(w->hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void platform_window_get_size(platform_window* w, int* width, int* height) {
    RECT r; GetClientRect(w->hwnd, &r);
    if (width) *width = r.right; if (height) *height = r.bottom;
}

void platform_window_get_framebuffer(platform_window* w, int* width, int* height) {
    platform_window_get_size(w, width, height);
}

float platform_window_scale(platform_window* w) { return 1.0f; }

void platform_window_get_pos(platform_window* w, int* x, int* y) {
    POINT p = { 0, 0 }; ClientToScreen(w->hwnd, &p);
    if (x) *x = p.x; if (y) *y = p.y;
}

void platform_window_set_pos(platform_window* w, int x, int y) {
    RECT r = { x, y, x, y };
    AdjustWindowRect(&r, GetWindowLongW(w->hwnd, GWL_STYLE), FALSE);
    SetWindowPos(w->hwnd, NULL, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void platform_window_set_aspect(platform_window* w, int num, int den) { w->aspect_num = num; w->aspect_den = den; }

void platform_window_set_fullscreen(platform_window* w, bool on) {
    if (on == w->fullscreen) return;
    if (on) {
        w->saved_style = GetWindowLongW(w->hwnd, GWL_STYLE);
        GetWindowRect(w->hwnd, &w->saved_rect);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongW(w->hwnd, GWL_STYLE, w->saved_style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(w->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(w->hwnd, GWL_STYLE, w->saved_style);
        SetWindowPos(w->hwnd, NULL, w->saved_rect.left, w->saved_rect.top,
            w->saved_rect.right - w->saved_rect.left, w->saved_rect.bottom - w->saved_rect.top,
            SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    w->fullscreen = on;
}

void platform_window_safe_area(platform_window* w, int* t, int* l, int* b, int* r) {
    if (t) *t = 0; if (l) *l = 0; if (b) *b = 0; if (r) *r = 0;
}

void platform_window_native(platform_window* w, platform_native* out) {
    out->kind = PLATFORM_NATIVE_WIN32;
    out->a = GetModuleHandleW(NULL);
    out->b = w->hwnd;
    out->window = 0;
}

void platform_set_cursor(platform_window* w, int kind) {
    switch (kind) {
        case PLATFORM_CURSOR_HRESIZE: w->cursor = LoadCursorW(NULL, IDC_SIZEWE); break;
        case PLATFORM_CURSOR_VRESIZE: w->cursor = LoadCursorW(NULL, IDC_SIZENS); break;
        case PLATFORM_CURSOR_IBEAM:   w->cursor = LoadCursorW(NULL, IDC_IBEAM);  break;
        case PLATFORM_CURSOR_HAND:    w->cursor = LoadCursorW(NULL, IDC_HAND);   break;
        case PLATFORM_CURSOR_DRESIZE: w->cursor = LoadCursorW(NULL, IDC_SIZENWSE); break;
        case PLATFORM_CURSOR_ARESIZE: w->cursor = LoadCursorW(NULL, IDC_SIZENESW); break;
        default:                      w->cursor = NULL; break;
    }
    SetCursor(w->cursor ? w->cursor : LoadCursorW(NULL, IDC_ARROW));
}

void platform_cursor_lock(platform_window* w, int on) {
    if (w->locked == (on != 0)) return;
    w->locked = on != 0;
    ShowCursor(on ? FALSE : TRUE);
}

void platform_warp_cursor(platform_window* w, int x, int y) {
    POINT p = { x, y };
    ClientToScreen(w->hwnd, &p);
    SetCursorPos(p.x, p.y);
}

/* wasapi shared mode on the default capture endpoint, in the mix format it gives us */
static IAudioClient*        g_mic;
static IAudioCaptureClient* g_mic_cap;
static WAVEFORMATEX*        g_mic_fmt;
bool platform_mic_open(int* rate) {
    if (g_mic) return true;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = NULL;
    IMMDevice* dev = NULL;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&en))) return false;
    HRESULT hr = en->lpVtbl->GetDefaultAudioEndpoint(en, eCapture, eConsole, &dev);
    en->lpVtbl->Release(en);
    if (FAILED(hr)) return false;
    hr = dev->lpVtbl->Activate(dev, &IID_IAudioClient, CLSCTX_ALL, NULL, (void**)&g_mic);
    dev->lpVtbl->Release(dev);
    if (FAILED(hr)) return false;
    g_mic->lpVtbl->GetMixFormat(g_mic, &g_mic_fmt);
    hr = g_mic->lpVtbl->Initialize(g_mic, AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, g_mic_fmt, NULL);
    if (SUCCEEDED(hr)) hr = g_mic->lpVtbl->GetService(g_mic, &IID_IAudioCaptureClient, (void**)&g_mic_cap);
    if (SUCCEEDED(hr)) hr = g_mic->lpVtbl->Start(g_mic);
    if (FAILED(hr)) { platform_mic_close(); return false; }
    *rate = (int)g_mic_fmt->nSamplesPerSec;
    return true;
}
int platform_mic_read(int16_t* out, int frames) {
    if (!g_mic_cap) return -1;
    UINT32 avail = 0;
    if (FAILED(g_mic_cap->lpVtbl->GetNextPacketSize(g_mic_cap, &avail)) || avail == 0) return 0;
    BYTE* data; UINT32 n; DWORD flags;
    if (FAILED(g_mic_cap->lpVtbl->GetBuffer(g_mic_cap, &data, &n, &flags, NULL, NULL))) return 0;
    int ch = g_mic_fmt->nChannels, take = (int)n < frames ? (int)n : frames;
    bool f32 = g_mic_fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
              (g_mic_fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && g_mic_fmt->wBitsPerSample == 32);
    for (int i = 0; i < take; i++) {
        float v = 0;
        for (int c = 0; c < ch; c++)
            v += f32 ? ((float*)data)[i * ch + c] : ((int16_t*)data)[i * ch + c] / 32768.0f;
        v /= ch;
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) v = 0;
        out[i] = (int16_t)(v > 1 ? 32767 : v < -1 ? -32768 : v * 32767);
    }
    g_mic_cap->lpVtbl->ReleaseBuffer(g_mic_cap, n);
    return take;
}
void platform_mic_close(void) {
    if (g_mic) g_mic->lpVtbl->Stop(g_mic);
    if (g_mic_cap) g_mic_cap->lpVtbl->Release(g_mic_cap);
    if (g_mic)     g_mic->lpVtbl->Release(g_mic);
    if (g_mic_fmt) CoTaskMemFree(g_mic_fmt);
    g_mic = NULL; g_mic_cap = NULL; g_mic_fmt = NULL;
}

void platform_set_clipboard(platform_window* w, const char* text) {
    if (!OpenClipboard(w->hwnd)) return;
    EmptyClipboard();
    int n = MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, NULL, 0);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(WCHAR));
    WCHAR* p = GlobalLock(h);
    MultiByteToWideChar(CP_UTF8, 0, text ? text : "", -1, p, n);
    GlobalUnlock(h);
    SetClipboardData(CF_UNICODETEXT, h);
    CloseClipboard();
}

const char* platform_get_clipboard(platform_window* w) {
    free(w->clip); w->clip = NULL;
    if (!OpenClipboard(w->hwnd)) return NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        WCHAR* p = GlobalLock(h);
        int n = WideCharToMultiByte(CP_UTF8, 0, p, -1, NULL, 0, NULL, NULL);
        w->clip = malloc(n);
        WideCharToMultiByte(CP_UTF8, 0, p, -1, w->clip, n, NULL, NULL);
        GlobalUnlock(h);
    }
    CloseClipboard();
    return w->clip;
}

static uint8_t* g_win_png;
void platform_set_clipboard_png(platform_window* w, const uint8_t* data, int n) {
    UINT fmt = RegisterClipboardFormatA("PNG");
    if (!OpenClipboard(w->hwnd)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n);
    memcpy(GlobalLock(h), data, n);
    GlobalUnlock(h);
    SetClipboardData(fmt, h);
    CloseClipboard();
}

const uint8_t* platform_get_clipboard_png(platform_window* w, int* n) {
    *n = 0;
    free(g_win_png); g_win_png = NULL;
    UINT fmt = RegisterClipboardFormatA("PNG");
    if (!OpenClipboard(w->hwnd)) return NULL;
    HANDLE h = GetClipboardData(fmt);
    if (h) {
        SIZE_T len = GlobalSize(h);
        g_win_png = malloc(len ? len : 1);
        memcpy(g_win_png, GlobalLock(h), len);
        GlobalUnlock(h);
        *n = (int)len;
    }
    CloseClipboard();
    return g_win_png;
}

void platform_show_keyboard(platform_window* w, bool show) {}

// xinput: 15 buttons in glfw gamepad order, 6 axes, 1 hat
static uint8_t g_pad_buttons[4][15];
static float   g_pad_axes[4][6];
static uint8_t g_pad_hats[4][1];

static bool pad_read(int j) {
    XINPUT_STATE s;
    if (j < 0 || j >= 4 || XInputGetState(j, &s) != ERROR_SUCCESS) return false;
    WORD b = s.Gamepad.wButtons;
    uint8_t* o = g_pad_buttons[j];
    o[0] = !!(b & XINPUT_GAMEPAD_A); o[1] = !!(b & XINPUT_GAMEPAD_B);
    o[2] = !!(b & XINPUT_GAMEPAD_X); o[3] = !!(b & XINPUT_GAMEPAD_Y);
    o[4] = !!(b & XINPUT_GAMEPAD_LEFT_SHOULDER); o[5] = !!(b & XINPUT_GAMEPAD_RIGHT_SHOULDER);
    o[6] = !!(b & XINPUT_GAMEPAD_BACK); o[7] = !!(b & XINPUT_GAMEPAD_START); o[8] = 0;
    o[9] = !!(b & XINPUT_GAMEPAD_LEFT_THUMB); o[10] = !!(b & XINPUT_GAMEPAD_RIGHT_THUMB);
    o[11] = !!(b & XINPUT_GAMEPAD_DPAD_UP); o[12] = !!(b & XINPUT_GAMEPAD_DPAD_RIGHT);
    o[13] = !!(b & XINPUT_GAMEPAD_DPAD_DOWN); o[14] = !!(b & XINPUT_GAMEPAD_DPAD_LEFT);
    float* a = g_pad_axes[j];
    a[0] = s.Gamepad.sThumbLX / 32767.f; a[1] = -s.Gamepad.sThumbLY / 32767.f;
    a[2] = s.Gamepad.sThumbRX / 32767.f; a[3] = -s.Gamepad.sThumbRY / 32767.f;
    a[4] = s.Gamepad.bLeftTrigger / 127.5f - 1; a[5] = s.Gamepad.bRightTrigger / 127.5f - 1;
    g_pad_hats[j][0] = (o[11] ? 1 : 0) | (o[12] ? 2 : 0) | (o[13] ? 4 : 0) | (o[14] ? 8 : 0);
    return true;
}

bool platform_joystick_present(int j) { XINPUT_STATE s; return j >= 0 && j < 4 && XInputGetState(j, &s) == ERROR_SUCCESS; }
const uint8_t* platform_joystick_buttons(int j, int* n) { if (!pad_read(j)) { *n = 0; return NULL; } *n = 15; return g_pad_buttons[j]; }
const float*   platform_joystick_axes   (int j, int* n) { if (!pad_read(j)) { *n = 0; return NULL; } *n = 6;  return g_pad_axes[j]; }
const uint8_t* platform_joystick_hats   (int j, int* n) { if (!pad_read(j)) { *n = 0; return NULL; } *n = 1;  return g_pad_hats[j]; }
bool platform_motion(float* accel, float* gyro) { return false; }
int platform_orientation(void) { return 0; }
const char* platform_device_id(void) { return ""; }
int platform_haptic(int ms, float strength) { return 0; }
bool platform_peer_start(const char* service) { return false; }
void platform_peer_stop(void) {}
bool platform_peer_connected(void) { return false; }
const char* platform_peer_name(void) { return ""; }
void platform_peer_send(const void* data, int len, bool reliable) {}
int platform_peer_poll(void* out, int max) { return 0; }

#elif defined(__ANDROID__)
// ================================================================ android
// NativeActivity calls in on the java thread; the app runs on its own,
// with a looper that carries those calls and the input queue to it
#include <jni.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android/looper.h>
#include <android/input.h>
#include <android/configuration.h>
#include <android/log.h>
#include <android/sensor.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>

struct platform_window {
    platform_key_fn    on_key;
    platform_char_fn   on_char;
    platform_mouse_fn  on_mouse;
    platform_cursor_fn on_cursor;
    platform_enter_fn  on_enter;
    platform_scroll_fn on_scroll;
    platform_drop_fn   on_drop;
    platform_size_fn   on_size;
    platform_touch_fn  on_touch;
    platform_focus_fn  on_focus;
    void*              user;
    char               keys[PLATFORM_KEY_LAST + 1];
    int                mods;
    bool               should_close;
    bool               fullscreen;
    int                aspect_num, aspect_den;
    char*              clip;
    float              scale;
};

enum { CMD_WINDOW = 1, CMD_QUEUE, CMD_FOCUS, CMD_BLUR, CMD_RESIZE, CMD_DESTROY };
enum { ID_CMD = 1, ID_INPUT, ID_SENSOR };

static ANativeActivity* g_activity;
static _Thread_local JNIEnv* g_env;
static _Thread_local jobject g_display;
static _Thread_local jmethodID g_rotation;
static ANativeWindow*   g_anw;
static ANativeWindow*   g_anw_pending;
static AInputQueue*     g_queue;
static AInputQueue*     g_queue_pending;
static ALooper*         g_looper;
static platform_window* g_win;
static pthread_t        g_thread;
static pthread_mutex_t  g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t   g_cond = PTHREAD_COND_INITIALIZER;
static int              g_cmd[2];
static int            (*g_main)(int, char**);
static bool             g_destroyed;
static double           g_t0;
static ASensorManager*    g_sensors;
static ASensorEventQueue* g_sensor_q;
static const ASensor*     g_accel_s;
static const ASensor*     g_gyro_s;
static float              g_accel[3];
static float              g_gyro[3];
static bool               g_motion;

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
double platform_time(void) { return now() - g_t0; }

const char* platform_surface_extension(void) { return "VK_KHR_android_surface"; }
int platform_is_kms(void) { return 0; }
int platform_kms_scanout_buffer(int* w, int* h, int* stride) { return -1; }
int platform_kms_open(int minor) { return -1; }
float platform_kms_density(int minor) { return 0.0f; }
int platform_kms_add_fb(int fd, int w, int h, int pitch) { return -1; }
void platform_kms_clear_fbs(void) {}
int platform_kms_back(void) { return -1; }
void platform_kms_wait(void) {}
void platform_kms_flip(int slot) {}
void platform_screen_power(int on) {}
int  platform_screen_dark(void) { return 0; }
int  platform_sleep(void) { return 0; }
int  platform_battery_draw(float* amps, float* volts) { return 0; }
void platform_kms_cursor_image(const uint32_t* argb, int w, int h, int hx, int hy) {}
void platform_cursor_ease(float amount) {}
void platform_key_repeat(int delay_ms, int rate) {}
int  platform_kms_mode_count(void) { return 0; }
int  platform_kms_mode_info(int i, int* w, int* h, int* hz) { return 0; }
int  platform_kms_mode_current(void) { return -1; }
int  platform_kms_set_mode(int i) { return 0; }
void platform_window_present_dmabuf(int fd, int w, int h, int stride, uint32_t fourcc) {}

static void send_cmd(int c) { u_char b = c; write(g_cmd[1], &b, 1); }

// the java side blocks until the app thread has taken the change: the
// window and the queue must not be used past their destroy callbacks
static void on_window(ANativeActivity* a, ANativeWindow* w) {
    pthread_mutex_lock(&g_lock);
    g_anw_pending = w;
    send_cmd(CMD_WINDOW);
    while (g_anw != w && !g_destroyed) pthread_cond_wait(&g_cond, &g_lock);
    pthread_mutex_unlock(&g_lock);
}
static void on_queue(ANativeActivity* a, AInputQueue* q) {
    pthread_mutex_lock(&g_lock);
    g_queue_pending = q;
    send_cmd(CMD_QUEUE);
    while (g_queue != q && !g_destroyed) pthread_cond_wait(&g_cond, &g_lock);
    pthread_mutex_unlock(&g_lock);
}
static void cb_window_created  (ANativeActivity* a, ANativeWindow* w) { on_window(a, w); }
static void cb_window_destroyed(ANativeActivity* a, ANativeWindow* w) { on_window(a, NULL); }
static void cb_window_resized  (ANativeActivity* a, ANativeWindow* w) { send_cmd(CMD_RESIZE); }
static void cb_queue_created   (ANativeActivity* a, AInputQueue* q)   { on_queue(a, q); }
static void cb_queue_destroyed (ANativeActivity* a, AInputQueue* q)   { on_queue(a, NULL); }
// the whole screen: bars hidden until swiped in, under the
// camera's cutout too. java on the ui thread (this callback's)
static void immersive(ANativeActivity* a) {
    JNIEnv* env = a->env;
    jclass  act = (*env)->GetObjectClass(env, a->clazz);
    jobject win = (*env)->CallObjectMethod(env, a->clazz,
        (*env)->GetMethodID(env, act, "getWindow", "()Landroid/view/Window;"));
    jclass  wc  = (*env)->GetObjectClass(env, win);
    jobject lp  = (*env)->CallObjectMethod(env, win,
        (*env)->GetMethodID(env, wc, "getAttributes",
            "()Landroid/view/WindowManager$LayoutParams;"));
    jclass  lc  = (*env)->GetObjectClass(env, lp);
    jfieldID cut = (*env)->GetFieldID(env, lc, "layoutInDisplayCutoutMode", "I");
    // LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
    if (cut && (*env)->GetIntField(env, lp, cut) != 1) {
        (*env)->SetIntField(env, lp, cut, 1);
        (*env)->CallVoidMethod(env, win, (*env)->GetMethodID(env, wc, "setAttributes",
            "(Landroid/view/WindowManager$LayoutParams;)V"), lp);
    }
    jobject dv = (*env)->CallObjectMethod(env, win,
        (*env)->GetMethodID(env, wc, "getDecorView", "()Landroid/view/View;"));
    jclass  vc = (*env)->GetObjectClass(env, dv);
    // IMMERSIVE_STICKY, the bars hidden, laid out as if gone
    (*env)->CallVoidMethod(env, dv,
        (*env)->GetMethodID(env, vc, "setSystemUiVisibility", "(I)V"), 0x1706);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
    (*env)->DeleteLocalRef(env, vc);  (*env)->DeleteLocalRef(env, dv);
    (*env)->DeleteLocalRef(env, lc);  (*env)->DeleteLocalRef(env, lp);
    (*env)->DeleteLocalRef(env, wc);  (*env)->DeleteLocalRef(env, win);
    (*env)->DeleteLocalRef(env, act);
}

static void cb_focus(ANativeActivity* a, int has) {
    if (has) immersive(a);
    send_cmd(has ? CMD_FOCUS : CMD_BLUR);
}

// the app thread outlives a recreated activity
static bool g_running;
static bool g_landscape_req;
static void cb_destroy(ANativeActivity* a) { }

static void key_event(platform_window* w, int key, int scan, int action, int mods) {
    if (key >= 0 && key <= PLATFORM_KEY_LAST) w->keys[key] = action != PLATFORM_RELEASE;
    if (w->on_key) w->on_key(w, key, scan, action, mods);
}

// the few keys a phone sends: its own back key, a hardware keyboard's
// letters, digits and navigation. text arrives as those same keys
static int keycode_to_key(int32_t k, int meta, uint32_t* cp) {
    *cp = 0;
    bool shift = (meta & AMETA_SHIFT_ON) != 0;
    if (k >= AKEYCODE_A && k <= AKEYCODE_Z) { *cp = (shift ? 'A' : 'a') + (k - AKEYCODE_A); return PLATFORM_KEY_A + (k - AKEYCODE_A); }
    if (k >= AKEYCODE_0 && k <= AKEYCODE_9) { *cp = '0' + (k - AKEYCODE_0); return PLATFORM_KEY_0 + (k - AKEYCODE_0); }
    switch (k) {
        case AKEYCODE_SPACE:      *cp = ' '; return PLATFORM_KEY_SPACE;
        case AKEYCODE_PERIOD:     *cp = '.'; return PLATFORM_KEY_PERIOD;
        case AKEYCODE_COMMA:      *cp = ','; return PLATFORM_KEY_COMMA;
        case AKEYCODE_MINUS:      *cp = '-'; return PLATFORM_KEY_MINUS;
        case AKEYCODE_SLASH:      *cp = '/'; return PLATFORM_KEY_SLASH;
        case AKEYCODE_ENTER:      return PLATFORM_KEY_ENTER;
        case AKEYCODE_DEL:        return PLATFORM_KEY_BACKSPACE;
        case AKEYCODE_FORWARD_DEL:return PLATFORM_KEY_DELETE;
        case AKEYCODE_TAB:        return PLATFORM_KEY_TAB;
        case AKEYCODE_ESCAPE:
        case AKEYCODE_BACK:       return PLATFORM_KEY_ESCAPE;
        case AKEYCODE_DPAD_UP:    return PLATFORM_KEY_UP;
        case AKEYCODE_DPAD_DOWN:  return PLATFORM_KEY_DOWN;
        case AKEYCODE_DPAD_LEFT:  return PLATFORM_KEY_LEFT;
        case AKEYCODE_DPAD_RIGHT: return PLATFORM_KEY_RIGHT;
        case AKEYCODE_MOVE_HOME:  return PLATFORM_KEY_HOME;
        case AKEYCODE_MOVE_END:   return PLATFORM_KEY_END;
        case AKEYCODE_PAGE_UP:    return PLATFORM_KEY_PAGE_UP;
        case AKEYCODE_PAGE_DOWN:  return PLATFORM_KEY_PAGE_DOWN;
        case AKEYCODE_SHIFT_LEFT: return PLATFORM_KEY_LEFT_SHIFT;
        case AKEYCODE_SHIFT_RIGHT:return PLATFORM_KEY_RIGHT_SHIFT;
        case AKEYCODE_CTRL_LEFT:  return PLATFORM_KEY_LEFT_CONTROL;
        case AKEYCODE_CTRL_RIGHT: return PLATFORM_KEY_RIGHT_CONTROL;
        case AKEYCODE_ALT_LEFT:   return PLATFORM_KEY_LEFT_ALT;
        case AKEYCODE_ALT_RIGHT:  return PLATFORM_KEY_RIGHT_ALT;
    }
    return -1;
}

static int mods_of(int meta) {
    return ((meta & AMETA_SHIFT_ON) ? PLATFORM_MOD_SHIFT   : 0) |
           ((meta & AMETA_CTRL_ON)  ? PLATFORM_MOD_CONTROL : 0) |
           ((meta & AMETA_ALT_ON)   ? PLATFORM_MOD_ALT     : 0) |
           ((meta & AMETA_META_ON)  ? PLATFORM_MOD_SUPER   : 0);
}

static void touch(platform_window* w, int id, int phase, float px, float py) {
    double x = px / w->scale, y = py / w->scale;
    if (w->on_touch) w->on_touch(w, id, phase, x, y);
    // the first finger doubles as the mouse so pointer code runs unchanged
    if (id != 0) return;
    if (w->on_cursor) w->on_cursor(w, x, y);
    if (phase == PLATFORM_TOUCH_BEGIN && w->on_mouse)
        w->on_mouse(w, PLATFORM_MOUSE_LEFT, PLATFORM_PRESS, 0);
    if ((phase == PLATFORM_TOUCH_END || phase == PLATFORM_TOUCH_CANCEL) && w->on_mouse)
        w->on_mouse(w, PLATFORM_MOUSE_LEFT, PLATFORM_RELEASE, 0);
    if ((phase == PLATFORM_TOUCH_END || phase == PLATFORM_TOUCH_CANCEL) && w->on_enter)
        w->on_enter(w, 0);
}

// true when consumed. the back key is left to the system, which finishes
// the activity, after the app has seen it as escape
static bool handle_input(AInputEvent* ev) {
    platform_window* w = g_win;
    if (!w) return false;
    if (AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_KEY) {
        int32_t  k      = AKeyEvent_getKeyCode(ev);
        int      meta   = AKeyEvent_getMetaState(ev);
        int      action = AKeyEvent_getAction(ev) == AKEY_EVENT_ACTION_UP ? PLATFORM_RELEASE :
                          AKeyEvent_getRepeatCount(ev) ? PLATFORM_REPEAT : PLATFORM_PRESS;
        uint32_t cp;
        int      key = keycode_to_key(k, meta, &cp);
        if (key < 0) return false;
        w->mods = mods_of(meta);
        key_event(w, key, k, action, w->mods);
        if (cp && action != PLATFORM_RELEASE && w->on_char) w->on_char(w, cp);
        return k != AKEYCODE_BACK;
    }
    if (AInputEvent_getType(ev) != AINPUT_EVENT_TYPE_MOTION) return false;
    int32_t action = AMotionEvent_getAction(ev);
    int     masked = action & AMOTION_EVENT_ACTION_MASK;
    size_t  index  = (action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    size_t  count  = AMotionEvent_getPointerCount(ev);
    switch (masked) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN:
            touch(w, AMotionEvent_getPointerId(ev, index), PLATFORM_TOUCH_BEGIN,
                  AMotionEvent_getX(ev, index), AMotionEvent_getY(ev, index));
            break;
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
            touch(w, AMotionEvent_getPointerId(ev, index), PLATFORM_TOUCH_END,
                  AMotionEvent_getX(ev, index), AMotionEvent_getY(ev, index));
            break;
        case AMOTION_EVENT_ACTION_MOVE:
            for (size_t i = 0; i < count; i++)
                touch(w, AMotionEvent_getPointerId(ev, i), PLATFORM_TOUCH_MOVE,
                      AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i));
            break;
        case AMOTION_EVENT_ACTION_CANCEL:
            for (size_t i = 0; i < count; i++)
                touch(w, AMotionEvent_getPointerId(ev, i), PLATFORM_TOUCH_CANCEL,
                      AMotionEvent_getX(ev, i), AMotionEvent_getY(ev, i));
            break;
        default: return false;
    }
    return true;
}

static void window_size(platform_window* w) {
    if (!g_anw || !w || !w->on_size) return;
    w->on_size(w, ANativeWindow_getWidth(g_anw), ANativeWindow_getHeight(g_anw));
}

// one pass over the looper: activity commands, then input. blocks for
// timeout_ms (-1 forever), which is how a windowless app idles
static void pump(int timeout_ms) {
    int   ident, events;
    void* data;
    while ((ident = ALooper_pollOnce(timeout_ms, NULL, &events, &data)) >= 0) {
        timeout_ms = 0;
        if (ident == ID_CMD) {
            u_char c;
            if (read(g_cmd[0], &c, 1) != 1) continue;
            pthread_mutex_lock(&g_lock);
            switch (c) {
                case CMD_WINDOW:
                    g_anw = g_anw_pending;
                    pthread_cond_broadcast(&g_cond);
                    break;
                case CMD_QUEUE:
                    if (g_queue) AInputQueue_detachLooper(g_queue);
                    g_queue = g_queue_pending;
                    if (g_queue) AInputQueue_attachLooper(g_queue, g_looper, ID_INPUT, NULL, NULL);
                    pthread_cond_broadcast(&g_cond);
                    break;
                case CMD_DESTROY:
                    g_destroyed = true;
                    if (g_win) g_win->should_close = true;
                    pthread_cond_broadcast(&g_cond);
                    break;
            }
            pthread_mutex_unlock(&g_lock);
            if (c == CMD_WINDOW || c == CMD_RESIZE) window_size(g_win);
            if ((c == CMD_FOCUS || c == CMD_BLUR) && g_win && g_win->on_focus) g_win->on_focus(g_win, c == CMD_FOCUS);
        } else if (ident == ID_INPUT && g_queue) {
            AInputEvent* ev;
            while (AInputQueue_getEvent(g_queue, &ev) >= 0) {
                if (AInputQueue_preDispatchEvent(g_queue, ev)) continue;
                AInputQueue_finishEvent(g_queue, ev, handle_input(ev));
            }
        } else if (ident == ID_SENSOR && g_sensor_q) {
            ASensorEvent e;
            while (ASensorEventQueue_getEvents(g_sensor_q, &e, 1) > 0) {
                // At rest Android reports the opposite of gravity.
                if (e.type == ASENSOR_TYPE_ACCELEROMETER) {
                    g_accel[0] = -e.acceleration.x / ASENSOR_STANDARD_GRAVITY;
                    g_accel[1] = -e.acceleration.y / ASENSOR_STANDARD_GRAVITY;
                    g_accel[2] = -e.acceleration.z / ASENSOR_STANDARD_GRAVITY;
                    g_motion = true;
                } else if (e.type == ASENSOR_TYPE_GYROSCOPE) {
                    g_gyro[0] = e.vector.x; g_gyro[1] = e.vector.y; g_gyro[2] = e.vector.z;
                }
            }
        }
    }
}

static void* app_thread(void* arg) {
    g_looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    ALooper_addFd(g_looper, g_cmd[0], ID_CMD, ALOOPER_EVENT_INPUT, NULL, NULL);
    g_sensors = ASensorManager_getInstanceForPackage("");
    if (g_sensors) {
        g_sensor_q = ASensorManager_createEventQueue(g_sensors, g_looper, ID_SENSOR, NULL, NULL);
        g_accel_s  = ASensorManager_getDefaultSensor(g_sensors, ASENSOR_TYPE_ACCELEROMETER);
        g_gyro_s   = ASensorManager_getDefaultSensor(g_sensors, ASENSOR_TYPE_GYROSCOPE);
        if (g_sensor_q && g_accel_s) { ASensorEventQueue_enableSensor(g_sensor_q, g_accel_s); ASensorEventQueue_setEventRate(g_sensor_q, g_accel_s, 16667); }
        if (g_sensor_q && g_gyro_s)  { ASensorEventQueue_enableSensor(g_sensor_q, g_gyro_s);  ASensorEventQueue_setEventRate(g_sensor_q, g_gyro_s,  16667); }
    }
    JavaVM* vm = g_activity->vm;
    (*vm)->AttachCurrentThread(vm, &g_env, NULL);
    g_main(0, NULL);
    if (g_env) (*vm)->DetachCurrentThread(vm);
    // the app is done: the activity goes with it, unless it went first
    if (!g_destroyed) ANativeActivity_finish(g_activity);
    pthread_mutex_lock(&g_lock);
    g_destroyed = true;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

void platform_android_start(void* activity, int (*main)(int, char**)) {
    ANativeActivity* a = (ANativeActivity*)activity;
    g_activity = a;
    g_main     = main;
    g_t0       = now();
    a->callbacks->onNativeWindowCreated   = cb_window_created;
    a->callbacks->onNativeWindowDestroyed = cb_window_destroyed;
    a->callbacks->onNativeWindowResized   = cb_window_resized;
    a->callbacks->onInputQueueCreated     = cb_queue_created;
    a->callbacks->onInputQueueDestroyed   = cb_queue_destroyed;
    a->callbacks->onWindowFocusChanged    = cb_focus;
    a->callbacks->onDestroy               = cb_destroy;
    ANativeActivity_setWindowFlags(a, AWINDOW_FLAG_FULLSCREEN | AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
    // a new activity for the running app: it keeps its thread
    if (g_running) {
        JNIEnv* env = a->env;
        jclass  cls = (*env)->GetObjectClass(env, a->clazz);
        jmethodID mid = (*env)->GetMethodID(env, cls, "setRequestedOrientation", "(I)V");
        if (mid) (*env)->CallVoidMethod(env, a->clazz, mid, g_landscape_req ? 6 : 7);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, cls);
        __android_log_print(ANDROID_LOG_INFO, "silver", "devices: activity replaced, app kept");
        return;
    }
    g_running = true;
    pipe(g_cmd);
    pthread_create(&g_thread, NULL, app_thread, NULL);
}

bool platform_init(void) { return true; }
void platform_terminate(void) {}

int platform_run(platform_loop_fn loop, void* ctx) {
    for (;;) {
        // no window: the app is in the background, and only the looper runs
        pump(g_anw ? 0 : -1);
        if (g_destroyed || (g_win && g_win->should_close)) return 0;
        if (!g_anw) continue;
        if (!loop(ctx)) return 0;
    }
}

void platform_poll(void) { pump(0); }

// the window is the activity's: this waits for it, then describes it
// the app's window shape picks the orientation: landscape when it is wider
// than tall. NativeActivity has no ndk call for it, so it goes through java
static void request_orientation(bool landscape) {
    g_landscape_req = landscape;
    JNIEnv* env = g_env;
    if (!env) {
        __android_log_print(ANDROID_LOG_INFO, "silver", "devices: orientation: no jni env");
        return;
    }
    jclass    cls = (*env)->GetObjectClass(env, g_activity->clazz);
    jmethodID mid = (*env)->GetMethodID(env, cls, "setRequestedOrientation", "(I)V");
    // ActivityInfo: SCREEN_ORIENTATION_SENSOR_LANDSCAPE = 6, SENSOR_PORTRAIT = 7
    if (mid) (*env)->CallVoidMethod(env, g_activity->clazz, mid, landscape ? 6 : 7);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); }
    __android_log_print(ANDROID_LOG_INFO, "silver", "devices: orientation %s mid=%p", landscape ? "landscape" : "portrait", (void*)mid);
    if (landscape && !g_display) {
        jmethodID get = (*env)->GetMethodID(env, cls, "getDisplay",
            "()Landroid/view/Display;");
        g_display = (*env)->CallObjectMethod(env, g_activity->clazz, get);
        if (g_display) {
            jclass dc = (*env)->GetObjectClass(env, g_display);
            g_rotation = (*env)->GetMethodID(env, dc, "getRotation", "()I");
            (*env)->DeleteLocalRef(env, dc);
        }
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    }
    (*env)->DeleteLocalRef(env, cls);
}

platform_window* platform_window_create(int width, int height, const char* title, bool visible) {
    platform_window* w = (platform_window*)calloc(1, sizeof(platform_window));
    request_orientation(width > height);
    AConfiguration* cfg = AConfiguration_new();
    AConfiguration_fromAssetManager(cfg, g_activity->assetManager);
    int density = AConfiguration_getDensity(cfg);
    AConfiguration_delete(cfg);
    w->scale      = density > 0 ? density / 160.0f : 1.0f;
    w->fullscreen = true;
    g_win = w;
    while (!g_anw && !g_destroyed) pump(-1);
    // the rotation lands as a new surface a moment later: wait for it so the
    // first swapchain is the right shape (3s cap: a locked rotation never comes)
    if (width > height) {
        double t0 = now();
        while (!g_destroyed && (!g_anw || ANativeWindow_getWidth(g_anw) < ANativeWindow_getHeight(g_anw)) && now() - t0 < 3.0)
            pump(50);
        // never leave without a surface: the rotated one may still be on its way
        while (!g_anw && !g_destroyed) pump(-1);
    }
    fprintf(stderr, "devices: window %dx%d px, scale %.2f\n",
        g_anw ? ANativeWindow_getWidth(g_anw) : 0, g_anw ? ANativeWindow_getHeight(g_anw) : 0, w->scale);
    return w;
}

void platform_window_destroy(platform_window* w) { if (w) { if (g_win == w) g_win = NULL; free(w->clip); free(w); } }
void platform_window_show(platform_window* w) {}
void platform_window_raise(platform_window* w) {}
void platform_window_hide(platform_window* w) {}
int  platform_window_refresh_hz(platform_window* w) { return 60; }
void platform_window_presented(platform_window* w, int pw, int ph) {}
void platform_screen_rect(platform_window* w, int* x, int* y, int* width, int* height) {
    *x = *y = 0;
    *width  = g_anw ? ANativeWindow_getWidth(g_anw) : 0;
    *height = g_anw ? ANativeWindow_getHeight(g_anw) : 0;
}
void platform_window_set_title(platform_window* w, const char* t) {}
void platform_window_set_resizable(platform_window* w, bool on) {}
void platform_window_set_size(platform_window* w, int width, int height) {}
void platform_window_get_size(platform_window* w, int* width, int* height) {
    if (width)  *width  = g_anw ? (int)(ANativeWindow_getWidth(g_anw)  / w->scale) : 0;
    if (height) *height = g_anw ? (int)(ANativeWindow_getHeight(g_anw) / w->scale) : 0;
}
void platform_window_get_framebuffer(platform_window* w, int* width, int* height) {
    if (width)  *width  = g_anw ? ANativeWindow_getWidth(g_anw)  : 0;
    if (height) *height = g_anw ? ANativeWindow_getHeight(g_anw) : 0;
}
float platform_window_scale(platform_window* w) { return w->scale; }
void platform_window_get_pos(platform_window* w, int* x, int* y) { if (x) *x = 0; if (y) *y = 0; }
void platform_window_set_pos(platform_window* w, int x, int y) {}
void platform_window_set_aspect(platform_window* w, int num, int den) {}
void platform_window_set_fullscreen(platform_window* w, bool on) {}
void platform_window_safe_area(platform_window* w, int* t, int* l, int* b, int* r) {
    if (t) *t = 0; if (l) *l = 0; if (b) *b = 0; if (r) *r = 0;
}
void platform_window_native(platform_window* w, platform_native* out) {
    out->kind = PLATFORM_NATIVE_ANDROID;
    out->a = g_anw;
    out->b = NULL;
    out->window = 0;
}
void platform_set_cursor(platform_window* w, int kind) {}
void platform_cursor_lock(platform_window* w, int on) {}
bool platform_mic_open(int* rate) { return false; }
int  platform_mic_read(int16_t* out, int frames) { return -1; }
void platform_mic_close(void) {}
void platform_warp_cursor(platform_window* w, int x, int y) {}
void platform_set_clipboard(platform_window* w, const char* text) {}
const char* platform_get_clipboard(platform_window* w) { return NULL; }
void platform_set_clipboard_png(platform_window* w, const uint8_t* data, int n) {}
const uint8_t* platform_get_clipboard_png(platform_window* w, int* n) { *n = 0; return NULL; }
void platform_show_keyboard(platform_window* w, bool show) {
    if (show) ANativeActivity_showSoftInput(g_activity, ANATIVEACTIVITY_SHOW_SOFT_INPUT_FORCED);
    else      ANativeActivity_hideSoftInput(g_activity, 0);
}
bool platform_joystick_present(int j) { return false; }
const uint8_t* platform_joystick_buttons(int j, int* n) { *n = 0; return NULL; }
const float*   platform_joystick_axes   (int j, int* n) { *n = 0; return NULL; }
const uint8_t* platform_joystick_hats   (int j, int* n) { *n = 0; return NULL; }
int platform_haptic(int ms, float strength) { return 0; }

// the sensor queue lives on the app thread's looper; pump() drains it
bool platform_motion(float* accel, float* gyro) {
    if (!g_motion) return false;
    if (accel) { accel[0] = g_accel[0]; accel[1] = g_accel[1]; accel[2] = g_accel[2]; }
    if (gyro)  { gyro[0]  = g_gyro[0];  gyro[1]  = g_gyro[1];  gyro[2]  = g_gyro[2];  }
    return true;
}
int platform_orientation(void) {
    if (!g_landscape_req || !g_rotation) return 0;
    int rotation = (*g_env)->CallIntMethod(g_env, g_display, g_rotation);
    // Display rotation runs opposite the phone's rotation.
    return rotation == 3 ? 1 : rotation == 1 ? 2 : 0;
}

const char* platform_device_id(void) { return ""; }
bool platform_peer_start(const char* service) { return false; }
void platform_peer_stop(void) {}
bool platform_peer_connected(void) { return false; }
const char* platform_peer_name(void) { return ""; }
void platform_peer_send(const void* data, int len, bool reliable) {}
int platform_peer_poll(void* out, int max) { return 0; }

#else
// ================================================================ linux / xcb
#include <xcb/xcb.h>
#include <xcb/randr.h>
#include <xcb/sync.h>
#include <xcb/xcbext.h>
#include <sys/uio.h>
#include <X11/keysym.h>
#include <alsa/asoundlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <linux/joystick.h>
#include <linux/input.h>
#include <glob.h>
#include <sched.h>
#include <dirent.h>
#include <signal.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <poll.h>
#include <math.h>

struct platform_window {
    platform_key_fn    on_key;
    platform_char_fn   on_char;
    platform_mouse_fn  on_mouse;
    platform_cursor_fn on_cursor;
    platform_enter_fn  on_enter;
    platform_scroll_fn on_scroll;
    platform_drop_fn   on_drop;
    platform_size_fn   on_size;
    platform_touch_fn  on_touch;
    platform_focus_fn  on_focus;
    void*              user;
    char               keys[PLATFORM_KEY_LAST + 1];
    int                mods;
    bool               should_close;
    bool               fullscreen;
    // mapped once: the wm owns _NET_WM_STATE from then on
    bool               shown;
    int                aspect_num, aspect_den;
    char*              clip;
    char*              clip_own;
    xcb_window_t       win;
    int                width, height;
    int                x, y;
    int                output_x, output_y, output_w, output_h;
    bool               position_known, output_known;
    xcb_cursor_t       cursor;
    xcb_cursor_t       blank;      // the invisible cursor while the mouse is locked
    xcb_atom_t         wm_delete;
    // xdnd: the source offering a drop, and whether it offers file uris
    xcb_window_t       xdnd_src;
    bool               xdnd_uris;
    // _NET_WM_SYNC_REQUEST: the wm shows a new size only once a frame
    // at that size is out; the value it asked for, owed till then
    xcb_sync_counter_t sync_counter;
    uint64_t           sync_value;
    bool               sync_owed;
    platform_window*   next;
};

static xcb_connection_t* g_conn;
static xcb_screen_t*     g_screen;
// the server's keycode -> keysym table, fetched once: no xcb-keysyms needed
static xcb_keysym_t*     g_syms;
static int               g_syms_min, g_syms_per, g_syms_count;
static platform_window*  g_windows;
static int randr_event, refresh_rate;

// kms: no x server (orbiter-os guest). the display itself is the vulkan
// surface (VK_KHR_display); input comes straight from evdev
static bool   g_kms;
// by event number: /dev/input/event<i> open while g_ev_on[i]
static int    g_ev[64];
static bool   g_ev_on[64];
static int    g_ev_n;
static int    g_ev_abs_max[64];
// each device's own axis ranges; a touchscreen (direct) is a finger
static int    g_ev_x0[64], g_ev_x1[64], g_ev_y0[64], g_ev_y1[64];
static bool   g_ev_direct[64];
// a touch begun (1) or ended (0) in this frame, else -1
static int    g_touch = -1;
// a multitouch screen (protocol B): each slot a finger; slot 0 is
// the mouse, the others go out as touches
#define MT_SLOTS 16
static bool   g_ev_mt[64];
static int    g_mt_x0, g_mt_x1, g_mt_y0, g_mt_y1;
static int    g_mt_cur;
static struct { double x, y; bool down, was, moved; } g_mt[MT_SLOTS];
static double g_ev_scan;
static double g_mx, g_my;
static bool   g_moved;
static int    g_drm_fd = -1;    // master: the guest scans out a dma-buf here
static uint32_t g_drm_conn;     // the connected connector
static bool   g_drm_dsi;        // it is a built-in panel
static int    g_drm_w, g_drm_h; // its preferred mode
// its density over 160, as Android counts it
static float  g_kms_scale = 1.0f;
// the screen dark (its power key): nothing flips, no touch counts
static bool   g_screen_off;
// the connector's modes, as drm lists them; the one shown
static drmModeModeInfo g_modes[64];
static int    g_mode_n, g_mode_i = -1;
static uint32_t g_drm_crtc;
static drmModeModeInfo g_drm_mode;
// a scanned-out dma-buf, cached by fd so re-presents only redraw
static int      g_scan_fd = -1;
static uint32_t g_scan_fb;

// scan out a venus-exported dma-buf: import it as a framebuffer once, then
// each frame flush it. the guest renders into this same GPU memory, and
// qemu shares the scanout resource to the host — the dma path, no vnc
// virtio-gpu will not scan out an arbitrary venus dma-buf (AddFB2 ENOENT).
// so KMS owns the scanout: a native virtio-gpu dumb buffer, exported as a
// dma-buf that venus imports and renders into. this is scanout-capable AND
// zero-copy — the guest's gpu writes the very memory the host scans out.
static uint32_t g_scan_handle;
static int      g_scan_w, g_scan_h;

// create the scanout dumb buffer + framebuffer, set the mode, and return a
// dma-buf fd for venus to import (with its stride). -1 on failure.
int platform_kms_scanout_buffer(int* w, int* h, int* stride) {
    if (!g_kms || g_drm_fd < 0) return -1;
    if (g_scan_fb == 0) {
        struct drm_mode_create_dumb c = { .width = g_drm_mode.hdisplay, .height = g_drm_mode.vdisplay, .bpp = 32 };
        if (drmIoctl(g_drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) {
            fprintf(stderr, "kms: create_dumb failed: %s\n", strerror(errno)); return -1;
        }
        g_scan_handle = c.handle;
        g_scan_w = c.width; g_scan_h = c.height;
        uint32_t handles[4] = { c.handle, 0, 0, 0 };
        uint32_t strides[4] = { c.pitch, 0, 0, 0 };
        uint32_t offsets[4] = { 0, 0, 0, 0 };
        // DRM_FORMAT_XRGB8888 is virtio-gpu's canonical scanout format
        uint32_t fourcc = 0x34325258;
        int rc = drmModeAddFB2(g_drm_fd, c.width, c.height, fourcc, handles, strides, offsets, &g_scan_fb, 0);
        if (rc) { fprintf(stderr, "kms: scanout AddFB2 failed: %s\n", strerror(errno)); return -1; }
        drmModeSetCrtc(g_drm_fd, g_drm_crtc, g_scan_fb, 0, 0, &g_drm_conn, 1, &g_drm_mode);
        int fd = -1;
        if (drmPrimeHandleToFD(g_drm_fd, c.handle, DRM_CLOEXEC | DRM_RDWR, &fd)) {
            fprintf(stderr, "kms: HandleToFD failed: %s\n", strerror(errno)); return -1;
        }
        g_scan_fd = fd;
        fprintf(stderr, "kms: scanout dumb %ux%u pitch %u fb %u fd %d\n", c.width, c.height, c.pitch, g_scan_fb, fd);
        if (stride) *stride = c.pitch;
    } else if (stride) {
        *stride = g_scan_w * 4;
    }
    if (w) *w = g_scan_w;
    if (h) *h = g_scan_h;
    return g_scan_fd;
}

// venus wrote a new frame into the scanout buffer; tell the host to re-read
void platform_window_present_dmabuf(int fd, int w, int h, int stride, uint32_t fourcc) {
    if (!g_kms || g_drm_fd < 0 || g_scan_fb == 0) return;
    drmModeClip clip = { 0, 0, (uint16_t)g_scan_w, (uint16_t)g_scan_h };
    drmModeDirtyFB(g_drm_fd, g_scan_fb, &clip, 1);
}

static double now(void);

// scanout on the card vulkan renders on: trinity names it by its
// drm minor. we stay master: page flips and the cursor plane are ours
static uint32_t g_cur_handle;   // the cursor plane's dumb buffer
static uint32_t*g_cur_px;
static int      g_cur_w, g_cur_h, g_cur_hx, g_cur_hy;
static bool     g_crtc_set, g_flip_pending;
static double   g_cx, g_cy;     // the eased pointer, what is drawn
static double   g_ease_t;
static float    g_ease = 0.3f;  // share of the way, per refresh
static int      g_cur_x = -1, g_cur_y = -1;

static void kms_cursor_default(void);

static void kms_cursor_put(void) {
    if (g_drm_fd < 0 || !g_drm_crtc || !g_cur_handle) return;
    int x = (int)lround(g_cx) - g_cur_hx, y = (int)lround(g_cy) - g_cur_hy;
    if (x == g_cur_x && y == g_cur_y) return;
    g_cur_x = x; g_cur_y = y;
    drmModeMoveCursor(g_drm_fd, g_drm_crtc, x, y);
}

// the process's threads onto its fastest cores (a phone's prime and
// big ones; within 75% of the fastest top clock): with no energy
// model the scheduler keeps a busy thread on a slow core. a PC's
// cores are alike: nothing changes
static void kms_fast_cores(void) {
    long top[256] = { 0 }, best = 0;
    int n = 0;
    for (; n < 256; n++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", n);
        FILE* f = fopen(p, "r");
        if (!f) break;
        if (fscanf(f, "%ld", &top[n]) != 1) top[n] = 0;
        fclose(f);
        if (top[n] > best) best = top[n];
    }
    if (n == 0 || best == 0) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    int fast = 0;
    for (int i = 0; i < n; i++)
        if (top[i] * 4 >= best * 3) { CPU_SET(i, &set); fast++; }
    if (fast == n) return;
    DIR* d = opendir("/proc/self/task");
    struct dirent* e;
    while (d && (e = readdir(d)))
        if (e->d_name[0] != '.') sched_setaffinity(atoi(e->d_name), sizeof set, &set);
    if (d) closedir(d);
    fprintf(stderr, "kms: on the %d fastest of %d cores\n", fast, n);
}

// the panel's density as platform_kms_open works it out, for an app
// that draws for orbiter and never takes the screen
float platform_kms_density(int minor) {
    char path[32];
    snprintf(path, sizeof(path), "/dev/dri/card%d", minor);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 1.0f;
    float sc = 1.0f;
    drmModeRes* res = drmModeGetResources(fd);
    for (int c = 0; res && c < res->count_connectors; c++) {
        drmModeConnector* conn = drmModeGetConnector(fd, res->connectors[c]);
        if (!conn) continue;
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0
            && conn->mmWidth > 0) {
            drmModeModeInfo* m = &conn->modes[0];
            for (int k = 0; k < conn->count_modes; k++)
                if (conn->modes[k].type & DRM_MODE_TYPE_PREFERRED) { m = &conn->modes[k]; break; }
            double s = floor(m->hdisplay * 25.4 / conn->mmWidth / 160.0);
            sc = s < 1.0 ? 1.0f : (float)s;
            drmModeFreeConnector(conn);
            break;
        }
        drmModeFreeConnector(conn);
    }
    if (res) drmModeFreeResources(res);
    close(fd);
    return sc;
}

static void kms_gpu_speed(bool fast);

// the boot's cube holds the screen until the shell opens it: it is
// stopped, and waited on (gone, or a zombie), three seconds at most
static void kms_stop_boot_picture(void) {
    FILE* f = fopen("/run/bootcube.pid", "r");
    if (!f) return;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (pid <= 1 || pid == getpid()) return;
    // as a user /run is not ours: the file (ours) is emptied instead
    if (unlink("/run/bootcube.pid")) truncate("/run/bootcube.pid", 0);
    kill(pid, SIGTERM);
    char st[64];
    snprintf(st, sizeof st, "/proc/%d/stat", pid);
    for (int i = 0; i < 300; i++) {
        if (i == 100) kill(pid, SIGKILL);
        FILE* s = fopen(st, "r");
        if (!s) return;
        char state = 0;
        int got = fscanf(s, "%*d (%*[^)]) %c", &state);
        fclose(s);
        if (got == 1 && state == 'Z') return;
        usleep(10000);
    }
}

int platform_kms_open(int minor) {
    kms_stop_boot_picture();
    kms_fast_cores();
    // the gpu's clock follows its load: the top clock heats it
    kms_gpu_speed(false);
    char path[32];
    snprintf(path, sizeof(path), "/dev/dri/card%d", minor);
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "kms: %s: %s\n", path, strerror(errno));
        return -1;
    }
    // a closing holder can keep the screen a moment longer; a user
    // (not root) gets it only by an open made while it is free
    int held = drmSetMaster(fd);
    for (int i = 0; held && i < 40; i++) {
        usleep(50000);
        int again = open(path, O_RDWR | O_CLOEXEC);
        if (again >= 0) { close(fd); fd = again; }
        held = drmSetMaster(fd);
    }
    if (held) fprintf(stderr, "kms: not master of %s: %s\n", path, strerror(errno));
    drmModeRes* res = drmModeGetResources(fd);
    drmModeConnector* conn = NULL;
    for (int c = 0; res && c < res->count_connectors && !conn; c++) {
        conn = drmModeGetConnector(fd, res->connectors[c]);
        if (conn && (conn->connection != DRM_MODE_CONNECTED || conn->count_modes == 0)) {
            drmModeFreeConnector(conn); conn = NULL;
        }
    }
    if (!conn) {
        fprintf(stderr, "kms: %s has no connected display\n", path);
        if (res) drmModeFreeResources(res);
        close(fd);
        return -1;
    }
    if (g_drm_fd >= 0) close(g_drm_fd);
    g_drm_fd   = fd;
    g_drm_conn = conn->connector_id;
    g_drm_dsi  = conn->connector_type == DRM_MODE_CONNECTOR_DSI;
    // the preferred mode, else the first
    g_drm_mode = conn->modes[0];
    g_mode_i = 0;
    for (int m = 0; m < conn->count_modes; m++)
        if (conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) { g_drm_mode = conn->modes[m]; g_mode_i = m; break; }
    g_mode_n = conn->count_modes < 64 ? conn->count_modes : 64;
    for (int m = 0; m < g_mode_n; m++) g_modes[m] = conn->modes[m];
    g_drm_w = g_drm_mode.hdisplay;
    g_drm_h = g_drm_mode.vdisplay;
    // a phone's panel says its width: density from it, whole steps
    if (conn->mmWidth > 0) {
        double dpi = g_drm_w * 25.4 / conn->mmWidth;
        double sc  = floor(dpi / 160.0);
        g_kms_scale = sc < 1.0 ? 1.0f : (float)sc;
    }
    fprintf(stderr, "kms: %u mm wide, scale %.2f\n", conn->mmWidth, g_kms_scale);
    // the crtc it drives now, else the first its encoders can take
    g_drm_crtc = 0;
    drmModeEncoder* enc = conn->encoder_id ? drmModeGetEncoder(fd, conn->encoder_id) : NULL;
    if (enc) { g_drm_crtc = enc->crtc_id; drmModeFreeEncoder(enc); }
    for (int e = 0; !g_drm_crtc && e < conn->count_encoders; e++) {
        drmModeEncoder* en = drmModeGetEncoder(fd, conn->encoders[e]);
        for (int k = 0; en && k < res->count_crtcs && !g_drm_crtc; k++)
            if (en->possible_crtcs & (1u << k)) g_drm_crtc = res->crtcs[k];
        if (en) drmModeFreeEncoder(en);
    }
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    g_crtc_set = false;
    g_flip_pending = false;
    for (platform_window* w = g_windows; w; w = w->next) { w->width = g_drm_w; w->height = g_drm_h; }
    g_mx = g_cx = g_drm_w * 0.5; g_my = g_cy = g_drm_h * 0.5;
    fprintf(stderr, "kms: %s connector %u crtc %u %dx%d at %u Hz\n", path, g_drm_conn,
        g_drm_crtc, g_drm_w, g_drm_h, g_drm_mode.vrefresh);
    kms_cursor_default();
    return 0;
}

// the scanout buffers: dma-bufs (vulkan's LINEAR images) as framebuffers
static uint32_t g_fbs[4];
static int      g_fb_n, g_back;

// a slot for the next buffer, -1 when it does not take
int platform_kms_add_fb(int fd, int w, int h, int pitch) {
    if (g_drm_fd < 0 || g_fb_n >= 4) return -1;
    uint32_t handle = 0, fb = 0;
    if (drmPrimeFDToHandle(g_drm_fd, fd, &handle)) {
        fprintf(stderr, "kms: prime import: %s\n", strerror(errno)); return -1;
    }
    uint32_t hs[4] = { handle }, ps[4] = { (uint32_t)pitch }, os[4] = { 0 };
    // linear, said: nvidia takes a buffer with no modifier as tiled
    uint64_t mods[4] = { 0 };
    // DRM_FORMAT_XRGB8888: vulkan's B8G8R8A8 in memory
    if (drmModeAddFB2WithModifiers(g_drm_fd, w, h, 0x34325258, hs, ps, os, mods,
                                   &fb, DRM_MODE_FB_MODIFIERS)) {
        fprintf(stderr, "kms: AddFB2 %dx%d pitch %d fd %d: %s\n", w, h, pitch, fd, strerror(errno));
        return -1;
    }
    g_fbs[g_fb_n] = fb;
    return g_fb_n++;
}

// every buffer goes (a new size makes them again)
void platform_kms_clear_fbs(void) {
    for (int i = 0; i < g_fb_n; i++) if (g_drm_fd >= 0) drmModeRmFB(g_drm_fd, g_fbs[i]);
    g_fb_n = 0;
    g_back = 0;
    g_crtc_set = false;
}

// the slot to draw next: never the one on screen or flipping in
int platform_kms_back(void) { return g_fb_n > 0 ? g_back : -1; }

static void kms_flipped(int fd, unsigned seq, unsigned sec, unsigned usec, void* data) {
    g_flip_pending = false;
}

// the last flip has reached the screen: its old buffer is free again
void platform_kms_wait(void) {
    drmEventContext ev = { .version = 2, .page_flip_handler = kms_flipped };
    while (g_flip_pending && g_drm_fd >= 0) {
        struct pollfd p = { .fd = g_drm_fd, .events = POLLIN };
        if (poll(&p, 1, 100) <= 0) { g_flip_pending = false; break; }
        drmHandleEvent(g_drm_fd, &ev);
    }
}

// show a slot at the next vblank; the first one sets the mode
void platform_kms_flip(int slot) {
    if (g_drm_fd < 0 || !g_drm_crtc || slot < 0 || slot >= g_fb_n) return;
    // a dark screen takes no frames
    if (g_screen_off) return;
    uint32_t fb = g_fbs[slot];
    g_back = (slot + 1) % g_fb_n;
    if (!g_crtc_set) {
        static bool told;
        if (drmModeSetCrtc(g_drm_fd, g_drm_crtc, fb, 0, 0, &g_drm_conn, 1, &g_drm_mode)) {
            if (!told) {
                fprintf(stderr, "kms: SetCrtc fb %u crtc %u %ux%u: %s\n", fb,
                    g_drm_crtc, g_drm_mode.hdisplay, g_drm_mode.vdisplay, strerror(errno));
                // once more with the kernel's display log on: its reason
                // lands in dmesg (root only; else nothing changes)
                FILE* dbg = fopen("/sys/module/drm/parameters/debug", "w");
                if (dbg) { fputs("0x116", dbg); fclose(dbg); }
                drmModeSetCrtc(g_drm_fd, g_drm_crtc, fb, 0, 0, &g_drm_conn, 1, &g_drm_mode);
                dbg = fopen("/sys/module/drm/parameters/debug", "w");
                if (dbg) { fputs("0", dbg); fclose(dbg); }
            }
            told = true;
            return;
        }
        g_crtc_set = true;
        if (g_cur_handle && drmModeSetCursor(g_drm_fd, g_drm_crtc, g_cur_handle, g_cur_w, g_cur_h))
            fprintf(stderr, "kms: SetCursor: %s\n", strerror(errno));
        g_cur_x = g_cur_y = -(1 << 20);
        kms_cursor_put();
        return;
    }
    // one flip in flight: with three slots the back one is free
    platform_kms_wait();
    if (drmModePageFlip(g_drm_fd, g_drm_crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, NULL) == 0)
        g_flip_pending = true;
    else
        fprintf(stderr, "kms: PageFlip: %s\n", strerror(errno));
}

// the cursor plane's picture: premultiplied argb, w x h at most the
// plane's size, the point that clicks at hx, hy
void platform_kms_cursor_image(const uint32_t* argb, int w, int h, int hx, int hy) {
    // a built-in panel (a phone's, a tablet's) is touched, not pointed at
    if (g_drm_fd < 0 || g_drm_dsi) return;
    if (!g_cur_handle) {
        uint64_t cw = 64, ch = 64;
        drmGetCap(g_drm_fd, DRM_CAP_CURSOR_WIDTH, &cw);
        drmGetCap(g_drm_fd, DRM_CAP_CURSOR_HEIGHT, &ch);
        struct drm_mode_create_dumb c = { .width = (uint32_t)cw, .height = (uint32_t)ch, .bpp = 32 };
        if (drmIoctl(g_drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) {
            fprintf(stderr, "kms: cursor buffer: %s\n", strerror(errno)); return;
        }
        struct drm_mode_map_dumb m = { .handle = c.handle };
        if (drmIoctl(g_drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return;
        void* px = mmap(0, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, g_drm_fd, m.offset);
        if (px == MAP_FAILED) return;
        g_cur_handle = c.handle;
        g_cur_px = px;
        g_cur_w = (int)cw; g_cur_h = (int)ch;
    }
    memset(g_cur_px, 0, (size_t)g_cur_w * g_cur_h * 4);
    for (int y = 0; y < h && y < g_cur_h; y++)
        memcpy(g_cur_px + y * g_cur_w, argb + y * w, (size_t)(w < g_cur_w ? w : g_cur_w) * 4);
    g_cur_hx = hx; g_cur_hy = hy;
    if (g_crtc_set) {
        drmModeSetCursor(g_drm_fd, g_drm_crtc, g_cur_handle, g_cur_w, g_cur_h);
        g_cur_x = g_cur_y = -(1 << 20);
        kms_cursor_put();
    }
}

// distance from p to segment a..b
static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float ex = ax + t * dx - px, ey = ay + t * dy - py;
    return sqrtf(ex * ex + ey * ey);
}

// the arrow: white, a 1 px black edge, 16 samples a pixel
static void kms_cursor_default(void) {
    static const float pts[][2] = {
        { 0, 0 }, { 0, 17 }, { 4, 13.3f }, { 6.6f, 20 }, { 9.9f, 18.6f }, { 7.2f, 12.2f },
        { 12.2f, 12.2f } };
    const int n = 7, size = 32;
    const float s = g_drm_h > 1600 ? 1.6f : 1.2f, edge = 1.0f, at = 1.5f;
    uint32_t px[32 * 32];
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
        float white = 0, black = 0;
        for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++) {
            float qx = (x + (sx + 0.5f) / 4) - at, qy = (y + (sy + 0.5f) / 4) - at;
            bool in = false;
            float d = 1e9f;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                float ax = pts[j][0] * s, ay = pts[j][1] * s, bx = pts[i][0] * s, by = pts[i][1] * s;
                if ((ay > qy) != (by > qy) && qx < (bx - ax) * (qy - ay) / (by - ay) + ax) in = !in;
                float e = seg_dist(qx, qy, ax, ay, bx, by);
                if (e < d) d = e;
            }
            if (in && d > edge) white += 1;
            else if (in || d < edge * 0.5f) black += 1;
        }
        float a = (white + black) / 16.0f, v = white / 16.0f;
        uint32_t A = (uint32_t)(a * 255 + 0.5f), V = (uint32_t)(v * 255 + 0.5f);
        px[y * size + x] = A << 24 | V << 16 | V << 8 | V;
    }
    platform_kms_cursor_image(px, size, size, (int)at, (int)at);
}

void platform_cursor_ease(float amount) { g_ease = amount; }

// the screen's modes: how many, one's size and rate, the one shown
int platform_kms_mode_count(void) { return g_mode_n; }

int platform_kms_mode_info(int i, int* w, int* h, int* hz) {
    if (i < 0 || i >= g_mode_n) return 0;
    *w = g_modes[i].hdisplay; *h = g_modes[i].vdisplay; *hz = (int)g_modes[i].vrefresh;
    return 1;
}

int platform_kms_mode_current(void) { return g_mode_i; }

// another mode: set with the next frame, which comes at its size (the
// window is told its new size: trinity makes its scanout again)
int platform_kms_set_mode(int i) {
    if (g_drm_fd < 0 || i < 0 || i >= g_mode_n) return 0;
    g_drm_mode = g_modes[i];
    g_mode_i   = i;
    g_drm_w = g_drm_mode.hdisplay;
    g_drm_h = g_drm_mode.vdisplay;
    g_crtc_set = false;
    if (g_cx > g_drm_w - 1) g_cx = g_mx = g_drm_w - 1;
    if (g_cy > g_drm_h - 1) g_cy = g_my = g_drm_h - 1;
    for (platform_window* w = g_windows; w; w = w->next) {
        w->width = g_drm_w; w->height = g_drm_h;
        if (w->on_size) w->on_size(w, g_drm_w, g_drm_h);
    }
    fprintf(stderr, "kms: mode %dx%d at %u Hz\n", g_drm_w, g_drm_h, g_drm_mode.vrefresh);
    return 1;
}

// the keyboards' repeat (the kernel's, for the screen we own): the
// delay before it, presses a second; 0 leaves them as they are
static int g_rep_delay, g_rep_rate;

static void kms_repeat_on(int fd) {
    if (g_rep_delay <= 0 || g_rep_rate <= 0) return;
    unsigned int rep[2] = { (unsigned)g_rep_delay, (unsigned)(1000 / g_rep_rate) };
    ioctl(fd, EVIOCSREP, rep);
}

void platform_key_repeat(int delay_ms, int rate) {
    g_rep_delay = delay_ms;
    g_rep_rate  = rate;
    for (int i = 0; i < 64; i++)
        if (g_ev_on[i]) kms_repeat_on(g_ev[i]);
}

// toward the mouse each poll, per refresh at the mode's rate
static void kms_ease(platform_window* w) {
    double t = now();
    double dt = g_ease_t > 0 ? t - g_ease_t : 0;
    g_ease_t = t;
    if (dt > 0.25) dt = 0.25;
    double ex = g_mx - g_cx, ey = g_my - g_cy;
    if (ex == 0 && ey == 0) return;
    double hz = g_drm_mode.vrefresh > 0 ? g_drm_mode.vrefresh : 60;
    double keep = pow(1.0 - g_ease, dt * hz);
    g_cx += ex * (1 - keep);
    g_cy += ey * (1 - keep);
    if (fabs(g_mx - g_cx) < 0.05 && fabs(g_my - g_cy) < 0.05) { g_cx = g_mx; g_cy = g_my; }
    kms_cursor_put();
    if (w->on_cursor) w->on_cursor(w, g_cx / g_kms_scale, g_cy / g_kms_scale);
}

// every event node not yet open; usb ones come after startup
static void kms_open_inputs(void) {
    char path[32];
    for (int i = 0; i < 64; i++) {
        if (g_ev_on[i]) continue;
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        struct input_absinfo ai, bi;
        g_ev_abs_max[i] = ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0 ? ai.maximum : 0;
        // a touchscreen may give only its multitouch axes
        if (g_ev_abs_max[i] <= 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0)
            g_ev_abs_max[i] = ai.maximum;
        g_ev_x0[i] = ai.minimum;
        g_ev_x1[i] = ai.maximum;
        if (ioctl(fd, EVIOCGABS(ABS_Y), &bi) != 0 || bi.maximum <= 0)
            if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &bi) != 0)
                bi.minimum = bi.maximum = 0;
        g_ev_y0[i] = bi.minimum;
        g_ev_y1[i] = bi.maximum;
        unsigned long props = 0;
        ioctl(fd, EVIOCGPROP(sizeof props), &props);
        g_ev_direct[i] = (props >> INPUT_PROP_DIRECT) & 1;
        struct input_absinfo si, mx, my;
        g_ev_mt[i] = g_ev_direct[i] &&
            ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &si) == 0 && si.maximum > 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &mx) == 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &my) == 0;
        if (g_ev_mt[i]) {
            g_mt_x0 = mx.minimum; g_mt_x1 = mx.maximum;
            g_mt_y0 = my.minimum; g_mt_y1 = my.maximum;
            g_mt_cur = si.value >= 0 && si.value < MT_SLOTS ? si.value : 0;
        }
        g_ev[i] = fd;
        g_ev_on[i] = true;
        g_ev_n++;
        kms_repeat_on(fd);
        char name[128] = "";
        ioctl(fd, EVIOCGNAME(sizeof name), name);
        fprintf(stderr, "devices: input event%d %s\n", i, name);
    }
}

// evdev key code -> glfw key number
static int evkey_to_key(int c) {
    // evdev numbers keys by keyboard row; glfw by letter
    static const char* row1 = "qwertyuiop";
    static const char* row2 = "asdfghjkl";
    static const char* row3 = "zxcvbnm";
    if (c >= KEY_1 && c <= KEY_9)   return PLATFORM_KEY_0 + 1 + (c - KEY_1);
    if (c >= KEY_F1 && c <= KEY_F10) return PLATFORM_KEY_F1 + (c - KEY_F1);
    if (c == KEY_F11 || c == KEY_F12) return PLATFORM_KEY_F1 + 10 + (c - KEY_F11);
    if (c >= KEY_Q && c <= KEY_P)   return PLATFORM_KEY_A + (row1[c - KEY_Q] - 'a');
    if (c >= KEY_A && c <= KEY_L)   return PLATFORM_KEY_A + (row2[c - KEY_A] - 'a');
    if (c >= KEY_Z && c <= KEY_M)   return PLATFORM_KEY_A + (row3[c - KEY_Z] - 'a');
    if (c >= KEY_KP7 && c <= KEY_KP9) return PLATFORM_KEY_KP_0 + 7 + (c - KEY_KP7);
    if (c >= KEY_KP4 && c <= KEY_KP6) return PLATFORM_KEY_KP_0 + 4 + (c - KEY_KP4);
    if (c >= KEY_KP1 && c <= KEY_KP3) return PLATFORM_KEY_KP_0 + 1 + (c - KEY_KP1);
    switch (c) {
        case KEY_0:          return PLATFORM_KEY_0;
        case KEY_SPACE:      return PLATFORM_KEY_SPACE;
        case KEY_APOSTROPHE: return PLATFORM_KEY_APOSTROPHE;
        case KEY_COMMA:      return PLATFORM_KEY_COMMA;
        case KEY_MINUS:      return PLATFORM_KEY_MINUS;
        case KEY_DOT:        return PLATFORM_KEY_PERIOD;
        case KEY_SLASH:      return PLATFORM_KEY_SLASH;
        case KEY_SEMICOLON:  return PLATFORM_KEY_SEMICOLON;
        case KEY_EQUAL:      return PLATFORM_KEY_EQUAL;
        case KEY_LEFTBRACE:  return PLATFORM_KEY_LEFT_BRACKET;
        case KEY_BACKSLASH:  return PLATFORM_KEY_BACKSLASH;
        case KEY_RIGHTBRACE: return PLATFORM_KEY_RIGHT_BRACKET;
        case KEY_GRAVE:      return PLATFORM_KEY_GRAVE_ACCENT;
        case KEY_ESC:        return PLATFORM_KEY_ESCAPE;
        case KEY_ENTER:      return PLATFORM_KEY_ENTER;
        case KEY_TAB:        return PLATFORM_KEY_TAB;
        case KEY_BACKSPACE:  return PLATFORM_KEY_BACKSPACE;
        case KEY_INSERT:     return PLATFORM_KEY_INSERT;
        case KEY_DELETE:     return PLATFORM_KEY_DELETE;
        case KEY_RIGHT:      return PLATFORM_KEY_RIGHT;
        case KEY_LEFT:       return PLATFORM_KEY_LEFT;
        case KEY_DOWN:       return PLATFORM_KEY_DOWN;
        case KEY_UP:         return PLATFORM_KEY_UP;
        case KEY_PAGEUP:     return PLATFORM_KEY_PAGE_UP;
        case KEY_PAGEDOWN:   return PLATFORM_KEY_PAGE_DOWN;
        case KEY_HOME:       return PLATFORM_KEY_HOME;
        case KEY_END:        return PLATFORM_KEY_END;
        case KEY_CAPSLOCK:   return PLATFORM_KEY_CAPS_LOCK;
        case KEY_SCROLLLOCK: return PLATFORM_KEY_SCROLL_LOCK;
        case KEY_NUMLOCK:    return PLATFORM_KEY_NUM_LOCK;
        case KEY_SYSRQ:      return PLATFORM_KEY_PRINT_SCREEN;
        case KEY_PAUSE:      return PLATFORM_KEY_PAUSE;
        case KEY_KP0:        return PLATFORM_KEY_KP_0;
        case KEY_KPDOT:      return PLATFORM_KEY_KP_DECIMAL;
        case KEY_KPSLASH:    return PLATFORM_KEY_KP_DIVIDE;
        case KEY_KPASTERISK: return PLATFORM_KEY_KP_MULTIPLY;
        case KEY_KPMINUS:    return PLATFORM_KEY_KP_SUBTRACT;
        case KEY_KPPLUS:     return PLATFORM_KEY_KP_ADD;
        case KEY_KPENTER:    return PLATFORM_KEY_KP_ENTER;
        case KEY_KPEQUAL:    return PLATFORM_KEY_KP_EQUAL;
        case KEY_LEFTSHIFT:  return PLATFORM_KEY_LEFT_SHIFT;
        case KEY_LEFTCTRL:   return PLATFORM_KEY_LEFT_CONTROL;
        case KEY_LEFTALT:    return PLATFORM_KEY_LEFT_ALT;
        case KEY_LEFTMETA:   return PLATFORM_KEY_LEFT_SUPER;
        case KEY_RIGHTSHIFT: return PLATFORM_KEY_RIGHT_SHIFT;
        case KEY_RIGHTCTRL:  return PLATFORM_KEY_RIGHT_CONTROL;
        case KEY_RIGHTALT:   return PLATFORM_KEY_RIGHT_ALT;
        case KEY_RIGHTMETA:  return PLATFORM_KEY_RIGHT_SUPER;
        case KEY_COMPOSE:    return PLATFORM_KEY_MENU;
        case KEY_POWER:      return PLATFORM_KEY_POWER;
        case KEY_VOLUMEDOWN: return PLATFORM_KEY_VOLUME_DOWN;
        case KEY_VOLUMEUP:   return PLATFORM_KEY_VOLUME_UP;
    }
    return 0;
}

// us layout: the text a key press produces, 0 when none
static uint32_t evkey_to_char(int c, bool shift) {
    static const char* digits  = "1234567890";
    static const char* shifted = "!@#$%^&*()";
    if (c >= KEY_1 && c <= KEY_9) return (shift ? shifted : digits)[c - KEY_1];
    if (c == KEY_0) return shift ? ')' : '0';
    int k = evkey_to_key(c);
    if (k >= PLATFORM_KEY_A && k <= PLATFORM_KEY_Z) return shift ? k : k + ('a' - 'A');
    if (c >= KEY_KP1 && c <= KEY_KP3) return '1' + (c - KEY_KP1);
    if (c >= KEY_KP4 && c <= KEY_KP6) return '4' + (c - KEY_KP4);
    if (c >= KEY_KP7 && c <= KEY_KP9) return '7' + (c - KEY_KP7);
    switch (c) {
        case KEY_SPACE:      return ' ';
        case KEY_APOSTROPHE: return shift ? '"' : '\'';
        case KEY_COMMA:      return shift ? '<' : ',';
        case KEY_MINUS:      return shift ? '_' : '-';
        case KEY_DOT:        return shift ? '>' : '.';
        case KEY_SLASH:      return shift ? '?' : '/';
        case KEY_SEMICOLON:  return shift ? ':' : ';';
        case KEY_EQUAL:      return shift ? '+' : '=';
        case KEY_LEFTBRACE:  return shift ? '{' : '[';
        case KEY_BACKSLASH:  return shift ? '|' : '\\';
        case KEY_RIGHTBRACE: return shift ? '}' : ']';
        case KEY_GRAVE:      return shift ? '~' : '`';
        case KEY_KP0:        return '0';
        case KEY_KPDOT:      return '.';
        case KEY_KPSLASH:    return '/';
        case KEY_KPASTERISK: return '*';
        case KEY_KPMINUS:    return '-';
        case KEY_KPPLUS:     return '+';
        case KEY_KPEQUAL:    return '=';
    }
    return 0;
}

static void key_event(platform_window* w, int key, int scan, int action, int mods);

static int kms_mods(platform_window* w) {
    int m = 0;
    if (w->keys[PLATFORM_KEY_LEFT_SHIFT]   || w->keys[PLATFORM_KEY_RIGHT_SHIFT])   m |= PLATFORM_MOD_SHIFT;
    if (w->keys[PLATFORM_KEY_LEFT_CONTROL] || w->keys[PLATFORM_KEY_RIGHT_CONTROL]) m |= PLATFORM_MOD_CONTROL;
    if (w->keys[PLATFORM_KEY_LEFT_ALT]     || w->keys[PLATFORM_KEY_RIGHT_ALT])     m |= PLATFORM_MOD_ALT;
    if (w->keys[PLATFORM_KEY_LEFT_SUPER]   || w->keys[PLATFORM_KEY_RIGHT_SUPER])   m |= PLATFORM_MOD_SUPER;
    return m;
}

// the connector's DPMS: the panel on or off, the mode kept
// the gpu's clock: its top while the screen is lit (orbiter-os owns
// the machine; a frame waits on it), its governor's choice while dark
static void kms_gpu_speed(bool fast) {
    static int was = -1;
    if (was == fast) return;
    was = fast;
    glob_t g;
    if (glob("/sys/class/devfreq/*gpu*/governor", 0, NULL, &g) != 0) return;
    for (size_t i = 0; i < g.gl_pathc; i++) {
        int f = open(g.gl_pathv[i], O_WRONLY);
        if (f < 0) continue;
        const char* gv = fast ? "performance" : "simple_ondemand";
        if (write(f, gv, strlen(gv)) < 0)
            fprintf(stderr, "kms: gpu governor: %s\n", strerror(errno));
        close(f);
    }
    globfree(&g);
}

static void kms_screen(bool on) {
    if (g_drm_fd < 0 || !g_drm_conn) return;
    drmModeObjectProperties* ps = drmModeObjectGetProperties(g_drm_fd,
        g_drm_conn, DRM_MODE_OBJECT_CONNECTOR);
    for (uint32_t i = 0; ps && i < ps->count_props; i++) {
        drmModePropertyRes* pr = drmModeGetProperty(g_drm_fd, ps->props[i]);
        if (pr && strcmp(pr->name, "DPMS") == 0)
            if (drmModeConnectorSetProperty(g_drm_fd, g_drm_conn, pr->prop_id,
                    on ? DRM_MODE_DPMS_ON : DRM_MODE_DPMS_OFF))
                fprintf(stderr, "kms: DPMS: %s\n", strerror(errno));
        if (pr) drmModeFreeProperty(pr);
    }
    if (ps) drmModeFreeObjectProperties(ps);
    g_screen_off = !on;
    fprintf(stderr, "kms: screen %s\n", on ? "on" : "off");
}

// the app's word: the panel lit or dark
void platform_screen_power(int on) {
    if (g_drm_fd >= 0 && g_screen_off == (on != 0)) kms_screen(on != 0);
}

int platform_screen_dark(void) {
    return g_drm_fd >= 0 && g_screen_off;
}

// a sysfs file's first line, without its newline
static int sys_line(const char* f, char* out, size_t n) {
    FILE* fp = fopen(f, "r");
    if (!fp) return 0;
    int ok = fgets(out, (int)n, fp) != NULL;
    fclose(fp);
    if (ok) out[strcspn(out, "\n")] = 0;
    return ok;
}

// the whole machine asleep (suspend to memory) until a wakeup source
// (the power key, the modem, the clock's alarm) calls it back; the
// wakeup count first, so an event since it was read keeps it awake.
// 1 when it slept, 0 when it would not (not orbiter-os's screen, or
// an event came first)
int platform_sleep(void) {
    if (g_drm_fd < 0) return 0;
    char wc[32];
    if (!sys_line("/sys/power/wakeup_count", wc, sizeof wc)) return 0;
    FILE* fp = fopen("/sys/power/wakeup_count", "w");
    if (!fp) return 0;
    int held = fputs(wc, fp) >= 0;
    if (fclose(fp) != 0) held = 0;
    if (!held) return 0;
    sync();
    fp = fopen("/sys/power/state", "w");
    if (!fp) return 0;
    int ok = fputs("mem", fp) >= 0;
    if (fclose(fp) != 0) ok = 0;
    char why[64] = "?";
    sys_line("/sys/power/pm_wakeup_irq", why, sizeof why);
    fprintf(stderr, "sleep: %s, woken by irq %s\n",
            ok ? "slept" : "refused", why);
    return ok;
}

// the battery's current (amps, below 0 while it drains) and voltage
int platform_battery_draw(float* amps, float* volts) {
    DIR* d = opendir("/sys/class/power_supply");
    if (!d) return 0;
    struct dirent* e; int got = 0;
    while (!got && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char f[400], v[32];
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/type", e->d_name);
        if (!sys_line(f, v, sizeof v) || strcmp(v, "Battery") != 0)
            continue;
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/scope", e->d_name);
        if (sys_line(f, v, sizeof v) && strcmp(v, "Device") == 0) continue;
        char c[32], u[32];
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/current_now",
                 e->d_name);
        if (!sys_line(f, c, sizeof c)) continue;
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/voltage_now",
                 e->d_name);
        if (!sys_line(f, u, sizeof u)) continue;
        *amps  = (float)(atof(c) / 1e6);
        *volts = (float)(atof(u) / 1e6);
        got = 1;
    }
    closedir(d);
    return got;
}

// a multitouch screen's event: slots gathered, sent at the frame's end
static void kms_mt_event(platform_window* w, struct input_event* e) {
    if (e->type == EV_ABS) {
        if (e->code == ABS_MT_SLOT) {
            g_mt_cur = e->value >= 0 && e->value < MT_SLOTS ? e->value : -1;
            return;
        }
        if (g_mt_cur < 0) return;
        int xr = g_mt_x1 - g_mt_x0, yr = g_mt_y1 - g_mt_y0;
        if (e->code == ABS_MT_TRACKING_ID) {
            g_mt[g_mt_cur].down = e->value >= 0;
        } else if (e->code == ABS_MT_POSITION_X && xr > 0) {
            g_mt[g_mt_cur].x = (double)(e->value - g_mt_x0) / xr * w->width;
            g_mt[g_mt_cur].moved = true;
        } else if (e->code == ABS_MT_POSITION_Y && yr > 0) {
            g_mt[g_mt_cur].y = (double)(e->value - g_mt_y0) / yr * w->height;
            g_mt[g_mt_cur].moved = true;
        }
        return;
    }
    if (e->type != EV_SYN || e->code != SYN_REPORT) return;
    for (int i = 0; i < MT_SLOTS; i++) {
        bool turn = g_mt[i].down != g_mt[i].was;
        if (!turn && !(g_mt[i].moved && g_mt[i].down)) continue;
        double px = g_mt[i].x, py = g_mt[i].y;
        if (px < 0) px = 0; if (px > w->width - 1)  px = w->width - 1;
        if (py < 0) py = 0; if (py > w->height - 1) py = w->height - 1;
        if (i == 0) {
            // the first slot is the mouse, as one finger always was
            g_mx = g_cx = px;
            g_my = g_cy = py;
            kms_cursor_put();
            if (w->on_cursor) w->on_cursor(w, px / g_kms_scale, py / g_kms_scale);
            if (turn && w->on_mouse)
                w->on_mouse(w, PLATFORM_MOUSE_LEFT,
                    g_mt[i].down ? PLATFORM_PRESS : PLATFORM_RELEASE, w->mods);
        } else if (w->on_touch) {
            int ph = !turn ? PLATFORM_TOUCH_MOVE
                   : g_mt[i].down ? PLATFORM_TOUCH_BEGIN : PLATFORM_TOUCH_END;
            w->on_touch(w, i, ph, px / g_kms_scale, py / g_kms_scale);
        }
        g_mt[i].was = g_mt[i].down;
        g_mt[i].moved = false;
    }
}

static void kms_event(platform_window* w, int dev, struct input_event* e) {
    // dark: a touch in a pocket presses nothing
    if (g_screen_off && g_ev_direct[dev]) return;
    if (g_ev_mt[dev]) {
        // its single-touch copies (BTN_TOUCH, ABS_X) are left out
        if (e->type == EV_ABS || e->type == EV_SYN) kms_mt_event(w, e);
        if (e->type == EV_ABS || e->type == EV_SYN ||
            (e->type == EV_KEY && e->code == BTN_TOUCH)) return;
    }
    if (e->type == EV_KEY) {
        int c = e->code;
        // a finger down or up: sent with its frame, after the point
        if (c == BTN_TOUCH) {
            g_touch = e->value ? 1 : 0;
            return;
        }
        if (c == BTN_LEFT || c == BTN_RIGHT || c == BTN_MIDDLE) {
            int b = c == BTN_LEFT ? PLATFORM_MOUSE_LEFT : c == BTN_RIGHT ? PLATFORM_MOUSE_RIGHT : PLATFORM_MOUSE_MIDDLE;
            if (w->on_mouse) w->on_mouse(w, b, e->value ? PLATFORM_PRESS : PLATFORM_RELEASE, w->mods);
            return;
        }
        int key = evkey_to_key(c);
        if (!key) return;
        // evdev value: 0 release, 1 press, 2 autorepeat
        int action = e->value == 0 ? PLATFORM_RELEASE : e->value == 2 ? PLATFORM_REPEAT : PLATFORM_PRESS;
        if (key) w->keys[key] = action != PLATFORM_RELEASE;
        int mods = kms_mods(w);
        key_event(w, key, c, action, mods);
        if (action != PLATFORM_RELEASE && !(mods & (PLATFORM_MOD_CONTROL | PLATFORM_MOD_SUPER))) {
            uint32_t cp = evkey_to_char(c, (mods & PLATFORM_MOD_SHIFT) != 0);
            if (cp && w->on_char) w->on_char(w, cp);
        }
    } else if (e->type == EV_REL) {
        if (e->code == REL_X) { g_mx += e->value; g_moved = true; }
        else if (e->code == REL_Y) { g_my += e->value; g_moved = true; }
        else if (e->code == REL_WHEEL && w->on_scroll) w->on_scroll(w, 0, e->value);
        else if (e->code == REL_HWHEEL && w->on_scroll) w->on_scroll(w, e->value, 0);
    } else if (e->type == EV_ABS && g_ev_abs_max[dev] > 0) {
        // a tablet or touchscreen spans the whole screen, each axis
        // its own range
        int xr = g_ev_x1[dev] - g_ev_x0[dev], yr = g_ev_y1[dev] - g_ev_y0[dev];
        if ((e->code == ABS_X || e->code == ABS_MT_POSITION_X) && xr > 0) {
            g_mx = (double)(e->value - g_ev_x0[dev]) / xr * w->width;
            g_moved = true;
        } else if ((e->code == ABS_Y || e->code == ABS_MT_POSITION_Y) && yr > 0) {
            g_my = (double)(e->value - g_ev_y0[dev]) / yr * w->height;
            g_moved = true;
        }
    } else if (e->type == EV_SYN && (g_moved || g_touch >= 0)) {
        g_moved = false;
        if (g_mx < 0) g_mx = 0; if (g_mx > w->width - 1)  g_mx = w->width - 1;
        if (g_my < 0) g_my = 0; if (g_my > w->height - 1) g_my = w->height - 1;
        // a finger is where it is: no easing, the point before the press
        if (g_ev_direct[dev]) {
            g_cx = g_mx;
            g_cy = g_my;
            kms_cursor_put();
            if (w->on_cursor) w->on_cursor(w, g_cx / g_kms_scale, g_cy / g_kms_scale);
        }
        if (g_touch >= 0 && w->on_mouse)
            w->on_mouse(w, PLATFORM_MOUSE_LEFT,
                g_touch ? PLATFORM_PRESS : PLATFORM_RELEASE, w->mods);
        g_touch = -1;
    }
}

static void kms_poll(void) {
    platform_window* w = g_windows;
    if (!w) return;
    double t = now();
    if (t - g_ev_scan > 1.0) { g_ev_scan = t; kms_open_inputs(); }
    struct input_event ev[64];
    for (int i = 0; i < 64; i++) {
        if (!g_ev_on[i]) continue;
        for (;;) {
            ssize_t n = read(g_ev[i], ev, sizeof(ev));
            if (n < 0 && errno == ENODEV) {
                close(g_ev[i]);
                g_ev_on[i] = false;
                g_ev_n--;
                break;
            }
            if (n <= 0) break;
            for (int k = 0; k < (int)(n / sizeof(ev[0])); k++) kms_event(w, i, &ev[k]);
        }
    }
    kms_ease(w);
}

static xcb_keysym_t keysym_of(xcb_keycode_t code, int col) {
    int i = (int)code - g_syms_min;
    if (!g_syms || i < 0 || i >= g_syms_count || col >= g_syms_per) return 0;
    return g_syms[i * g_syms_per + col];
}

// at connect and again on MappingNotify (a layout switch)
static void fetch_keymap(void) {
    const xcb_setup_t* su = xcb_get_setup(g_conn);
    g_syms_min   = su->min_keycode;
    g_syms_count = su->max_keycode - su->min_keycode + 1;
    xcb_get_keyboard_mapping_reply_t* km = xcb_get_keyboard_mapping_reply(g_conn,
        xcb_get_keyboard_mapping(g_conn, su->min_keycode, (uint8_t)g_syms_count), NULL);
    if (!km) return;
    free(g_syms);
    g_syms_per = km->keysyms_per_keycode;
    int n = xcb_get_keyboard_mapping_keysyms_length(km);
    g_syms = malloc(n * sizeof(xcb_keysym_t));
    memcpy(g_syms, xcb_get_keyboard_mapping_keysyms(km), n * sizeof(xcb_keysym_t));
    free(km);
}
static double            g_t0;
static xcb_atom_t        A_XDND_AWARE, A_XDND_ENTER, A_XDND_POSITION, A_XDND_STATUS, A_XDND_DROP,
                         A_XDND_FINISHED, A_XDND_SELECTION, A_XDND_ACTION_COPY, A_URI_LIST;
// an event read ahead of its turn (autorepeat detection) is handled next
static xcb_generic_event_t* g_pending;

static xcb_generic_event_t* next_event(void) {
    xcb_generic_event_t* e = g_pending;
    g_pending = NULL;
    return e ? e : xcb_poll_for_event(g_conn);
}
static xcb_atom_t A_NET_WM_SYNC_REQUEST, A_NET_WM_SYNC_REQUEST_COUNTER;
static xcb_atom_t A_WM_PROTOCOLS, A_WM_DELETE, A_NET_WM_STATE, A_NET_WM_STATE_FULLSCREEN,
                  A_NET_ACTIVE_WINDOW,
                  A_CLIPBOARD, A_UTF8_STRING, A_TARGETS, A_PLATFORM_SEL, A_PNG;

// the picture on the clipboard (image/png), ours to serve; and one read
static uint8_t* g_clip_png;
static int      g_clip_png_n;
static uint8_t* g_png_got;
static int      g_png_got_n;

const char* platform_surface_extension(void) { return g_kms ? "VK_KHR_display" : "VK_KHR_xcb_surface"; }
int platform_is_kms(void) { return g_kms ? 1 : 0; }

static double now(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
double platform_time(void) { return now() - g_t0; }

static xcb_atom_t atom(const char* name) {
    xcb_intern_atom_cookie_t c = xcb_intern_atom(g_conn, 0, strlen(name), name);
    xcb_intern_atom_reply_t* r = xcb_intern_atom_reply(g_conn, c, NULL);
    xcb_atom_t a = r ? r->atom : XCB_NONE;
    free(r);
    return a;
}

static void handle(xcb_generic_event_t* ev);
static platform_window* find(xcb_window_t id) {
    for (platform_window* w = g_windows; w; w = w->next) if (w->win == id) return w;
    return NULL;
}

static int keysym_to_key(xcb_keysym_t s) {
    if (s >= XK_a && s <= XK_z) return PLATFORM_KEY_A + (s - XK_a);
    if (s >= XK_A && s <= XK_Z) return PLATFORM_KEY_A + (s - XK_A);
    if (s >= XK_0 && s <= XK_9) return PLATFORM_KEY_0 + (s - XK_0);
    if (s >= XK_F1 && s <= XK_F12) return PLATFORM_KEY_F1 + (s - XK_F1);
    if (s >= XK_KP_0 && s <= XK_KP_9) return PLATFORM_KEY_KP_0 + (s - XK_KP_0);
    switch (s) {
        case XK_space:        return PLATFORM_KEY_SPACE;
        case XK_apostrophe:   return PLATFORM_KEY_APOSTROPHE;
        case XK_comma:        return PLATFORM_KEY_COMMA;
        case XK_minus:        return PLATFORM_KEY_MINUS;
        case XK_period:       return PLATFORM_KEY_PERIOD;
        case XK_slash:        return PLATFORM_KEY_SLASH;
        case XK_semicolon:    return PLATFORM_KEY_SEMICOLON;
        case XK_equal:        return PLATFORM_KEY_EQUAL;
        case XK_bracketleft:  return PLATFORM_KEY_LEFT_BRACKET;
        case XK_backslash:    return PLATFORM_KEY_BACKSLASH;
        case XK_bracketright: return PLATFORM_KEY_RIGHT_BRACKET;
        case XK_grave:        return PLATFORM_KEY_GRAVE_ACCENT;
        case XK_Escape:       return PLATFORM_KEY_ESCAPE;
        case XK_Return:       return PLATFORM_KEY_ENTER;
        case XK_Tab: case XK_ISO_Left_Tab: return PLATFORM_KEY_TAB;
        case XK_BackSpace:    return PLATFORM_KEY_BACKSPACE;
        case XK_Insert:       return PLATFORM_KEY_INSERT;
        case XK_Delete:       return PLATFORM_KEY_DELETE;
        case XK_Right:        return PLATFORM_KEY_RIGHT;
        case XK_Left:         return PLATFORM_KEY_LEFT;
        case XK_Down:         return PLATFORM_KEY_DOWN;
        case XK_Up:           return PLATFORM_KEY_UP;
        case XK_Page_Up:      return PLATFORM_KEY_PAGE_UP;
        case XK_Page_Down:    return PLATFORM_KEY_PAGE_DOWN;
        case XK_Home:         return PLATFORM_KEY_HOME;
        case XK_End:          return PLATFORM_KEY_END;
        case XK_Caps_Lock:    return PLATFORM_KEY_CAPS_LOCK;
        case XK_Scroll_Lock:  return PLATFORM_KEY_SCROLL_LOCK;
        case XK_Num_Lock:     return PLATFORM_KEY_NUM_LOCK;
        case XK_Print:        return PLATFORM_KEY_PRINT_SCREEN;
        case XK_Pause:        return PLATFORM_KEY_PAUSE;
        case XK_KP_Decimal:   return PLATFORM_KEY_KP_DECIMAL;
        case XK_KP_Divide:    return PLATFORM_KEY_KP_DIVIDE;
        case XK_KP_Multiply:  return PLATFORM_KEY_KP_MULTIPLY;
        case XK_KP_Subtract:  return PLATFORM_KEY_KP_SUBTRACT;
        case XK_KP_Add:       return PLATFORM_KEY_KP_ADD;
        case XK_KP_Enter:     return PLATFORM_KEY_KP_ENTER;
        case XK_KP_Equal:     return PLATFORM_KEY_KP_EQUAL;
        case XK_Shift_L:      return PLATFORM_KEY_LEFT_SHIFT;
        case XK_Control_L:    return PLATFORM_KEY_LEFT_CONTROL;
        case XK_Alt_L:        return PLATFORM_KEY_LEFT_ALT;
        case XK_Super_L:      return PLATFORM_KEY_LEFT_SUPER;
        case XK_Shift_R:      return PLATFORM_KEY_RIGHT_SHIFT;
        case XK_Control_R:    return PLATFORM_KEY_RIGHT_CONTROL;
        case XK_Alt_R:        return PLATFORM_KEY_RIGHT_ALT;
        case XK_Super_R:      return PLATFORM_KEY_RIGHT_SUPER;
        case XK_Menu:         return PLATFORM_KEY_MENU;
    }
    return 0;
}

static int mods_of(uint16_t state) {
    int m = 0;
    if (state & XCB_MOD_MASK_SHIFT)   m |= PLATFORM_MOD_SHIFT;
    if (state & XCB_MOD_MASK_CONTROL) m |= PLATFORM_MOD_CONTROL;
    if (state & XCB_MOD_MASK_1)       m |= PLATFORM_MOD_ALT;
    if (state & XCB_MOD_MASK_4)       m |= PLATFORM_MOD_SUPER;
    return m;
}

// keysym → unicode: latin-1 direct, X's 0x1000000 offset, else none
static uint32_t keysym_to_unicode(xcb_keysym_t s) {
    if (s >= 0x20 && s <= 0x7e) return s;
    if (s >= 0xa0 && s <= 0xff) return s;
    if ((s & 0xff000000) == 0x01000000) return s & 0x00ffffff;
    if (s >= XK_KP_0 && s <= XK_KP_9) return '0' + (s - XK_KP_0);
    switch (s) {
        case XK_KP_Space:    return ' ';
        case XK_KP_Add:      return '+';
        case XK_KP_Subtract: return '-';
        case XK_KP_Multiply: return '*';
        case XK_KP_Divide:   return '/';
        case XK_KP_Decimal:  return '.';
        case XK_KP_Equal:    return '=';
    }
    return 0;
}

static void key_event(platform_window* w, int key, int scan, int action, int mods) {
    if (key < 0 || key > PLATFORM_KEY_LAST) key = 0;
    if (key) w->keys[key] = action != PLATFORM_RELEASE;
    w->mods = mods;
    if (w->on_key) w->on_key(w, key, scan, action, mods);
}

static void handle_selection_request(xcb_selection_request_event_t* e) {
    platform_window* w = find(e->owner);
    xcb_selection_notify_event_t n = {0};
    n.response_type = XCB_SELECTION_NOTIFY;
    n.requestor = e->requestor; n.selection = e->selection;
    n.target = e->target; n.property = XCB_NONE; n.time = e->time;
    if (w && g_clip_png) {
        uint32_t most = xcb_get_maximum_request_length(g_conn) * 4 - 64;
        if (e->target == A_TARGETS) {
            xcb_atom_t t[2] = { A_TARGETS, A_PNG };
            xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, e->requestor, e->property, XCB_ATOM_ATOM, 32, 2, t);
            n.property = e->property;
        } else if (e->target == A_PNG && (uint32_t)g_clip_png_n <= most) {
            // a picture past one request would need INCR: refused
            xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, e->requestor, e->property, A_PNG, 8,
                g_clip_png_n, g_clip_png);
            n.property = e->property;
        }
    } else if (w && w->clip_own) {
        if (e->target == A_TARGETS) {
            xcb_atom_t t[2] = { A_TARGETS, A_UTF8_STRING };
            xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, e->requestor, e->property, XCB_ATOM_ATOM, 32, 2, t);
            n.property = e->property;
        } else if (e->target == A_UTF8_STRING || e->target == XCB_ATOM_STRING) {
            xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, e->requestor, e->property, e->target, 8,
                strlen(w->clip_own), w->clip_own);
            n.property = e->property;
        }
    }
    xcb_send_event(g_conn, 0, e->requestor, XCB_EVENT_MASK_NO_EVENT, (const char*)&n);
    xcb_flush(g_conn);
}

// a drop: fetch the source's uri list through our selection property, turn
// file:// uris into paths, hand them to the app, and tell the source we are done
static void xdnd_receive(platform_window* w, xcb_timestamp_t t) {
    xcb_convert_selection(g_conn, w->win, A_XDND_SELECTION, A_URI_LIST, A_PLATFORM_SEL, t);
    xcb_flush(g_conn);
    char* data = NULL;
    double t0 = now();
    while (now() - t0 < 0.5 && !data) {
        xcb_generic_event_t* ev = next_event();
        if (!ev) { usleep(1000); continue; }
        if ((ev->response_type & ~0x80) == XCB_SELECTION_NOTIFY) {
            xcb_selection_notify_event_t* n = (void*)ev;
            if (n->property != XCB_NONE) {
                xcb_get_property_reply_t* r = xcb_get_property_reply(g_conn,
                    xcb_get_property(g_conn, 1, w->win, A_PLATFORM_SEL, XCB_ATOM_ANY, 0, 1 << 20), NULL);
                if (r) {
                    int len = xcb_get_property_value_length(r);
                    data = malloc(len + 1);
                    memcpy(data, xcb_get_property_value(r), len);
                    data[len] = 0;
                    free(r);
                }
            }
            free(ev);
            break;
        }
        handle(ev);
        free(ev);
    }
    int count = 0;
    const char* paths[256];
    for (char* line = data; line && *line && count < 256; ) {
        char* end = strpbrk(line, "\r\n");
        if (end) *end = 0;
        if (line[0] != '#' && strncmp(line, "file://", 7) == 0) {
            char* p = line + 7;
            if (strncmp(p, "localhost", 9) == 0) p += 9;
            // %XX escapes decode in place
            char* o = p;
            for (char* s = p; *s; s++, o++) {
                unsigned v;
                if (*s == '%' && sscanf(s + 1, "%2x", &v) == 1) { *o = (char)v; s += 2; }
                else *o = *s;
            }
            *o = 0;
            paths[count++] = p;
        }
        line = end ? end + 1 : NULL;
    }
    if (count && w->on_drop) w->on_drop(w, count, paths);
    free(data);
    xcb_client_message_event_t fin = { 0 };
    fin.response_type = XCB_CLIENT_MESSAGE;
    fin.format = 32;
    fin.window = w->xdnd_src;
    fin.type = A_XDND_FINISHED;
    fin.data.data32[0] = w->win;
    fin.data.data32[1] = count ? 1 : 0;
    fin.data.data32[2] = count ? A_XDND_ACTION_COPY : XCB_NONE;
    xcb_send_event(g_conn, 0, w->xdnd_src, XCB_EVENT_MASK_NO_EVENT, (const char*)&fin);
    xcb_flush(g_conn);
    w->xdnd_src = XCB_NONE;
}

static void handle(xcb_generic_event_t* ev) {
    int type = ev->response_type & 0x7f;
    if (randr_event &&
        (type == randr_event + XCB_RANDR_SCREEN_CHANGE_NOTIFY ||
         type == randr_event + XCB_RANDR_NOTIFY)) {
        refresh_rate = 0;
        for (platform_window* w = g_windows; w; w = w->next)
            w->position_known = w->output_known = false;
        return;
    }
    switch (type) {
        case XCB_CLIENT_MESSAGE: {
            xcb_client_message_event_t* e = (void*)ev;
            platform_window* w = find(e->window);
            if (!w) break;
            if (e->type == A_WM_PROTOCOLS && e->data.data32[0] == A_WM_DELETE) w->should_close = true;
            else if (e->type == A_WM_PROTOCOLS
                     && e->data.data32[0] == A_NET_WM_SYNC_REQUEST) {
                w->sync_value = (uint64_t)e->data.data32[2]
                              | ((uint64_t)e->data.data32[3] << 32);
                w->sync_owed  = true;
            }
            // xdnd: enter lists the offered types (three inline, more in a
            // property); position asks whether we take it; drop hands it over
            else if (e->type == A_XDND_ENTER) {
                w->xdnd_src  = e->data.data32[0];
                w->xdnd_uris = false;
                if (e->data.data32[1] & 1) {
                    xcb_get_property_reply_t* r = xcb_get_property_reply(g_conn,
                        xcb_get_property(g_conn, 0, w->xdnd_src, atom("XdndTypeList"), XCB_ATOM_ATOM, 0, 1024), NULL);
                    if (r) {
                        xcb_atom_t* ts = xcb_get_property_value(r);
                        int n = xcb_get_property_value_length(r) / 4;
                        for (int i = 0; i < n; i++) if (ts[i] == A_URI_LIST) w->xdnd_uris = true;
                        free(r);
                    }
                } else
                    for (int i = 2; i < 5; i++) if (e->data.data32[i] == A_URI_LIST) w->xdnd_uris = true;
            } else if (e->type == A_XDND_POSITION && w->xdnd_src) {
                // the pointer during a drag: the drop lands under it
                int16_t rx = (int16_t)(e->data.data32[2] >> 16);
                int16_t ry = (int16_t)(e->data.data32[2] & 0xffff);
                xcb_translate_coordinates_reply_t* tr = xcb_translate_coordinates_reply(g_conn,
                    xcb_translate_coordinates(g_conn, g_screen->root, w->win, rx, ry), NULL);
                if (tr) {
                    if (w->on_cursor) w->on_cursor(w, tr->dst_x, tr->dst_y);
                    free(tr);
                }
                xcb_client_message_event_t st = { 0 };
                st.response_type = XCB_CLIENT_MESSAGE;
                st.format = 32;
                st.window = w->xdnd_src;
                st.type = A_XDND_STATUS;
                st.data.data32[0] = w->win;
                st.data.data32[1] = w->xdnd_uris ? 1 : 0;
                st.data.data32[4] = w->xdnd_uris ? A_XDND_ACTION_COPY : XCB_NONE;
                xcb_send_event(g_conn, 0, w->xdnd_src, XCB_EVENT_MASK_NO_EVENT, (const char*)&st);
                xcb_flush(g_conn);
            } else if (e->type == A_XDND_DROP && w->xdnd_src) {
                xdnd_receive(w, e->data.data32[2]);
            }
            break;
        }
        case XCB_REPARENT_NOTIFY: {
            xcb_reparent_notify_event_t* e = (void*)ev;
            platform_window* w = find(e->window);
            if (w) w->position_known = w->output_known = false;
            break;
        }
        case XCB_CONFIGURE_NOTIFY: {
            xcb_configure_notify_event_t* e = (void*)ev;
            platform_window* w = find(e->window);
            if (!w) break;
            w->position_known = w->output_known = false;
            w->x = e->x; w->y = e->y;
            if (e->width != w->width || e->height != w->height) {
                w->width = e->width; w->height = e->height;
                if (w->on_size) w->on_size(w, w->width, w->height);
            }
            break;
        }
        case XCB_FOCUS_IN: {
            platform_window* w = find(((xcb_focus_in_event_t*)ev)->event);
            if (w && w->on_focus) w->on_focus(w, 1);
            break;
        }
        case XCB_FOCUS_OUT: {
            platform_window* w = find(((xcb_focus_out_event_t*)ev)->event);
            if (!w) break;
            memset(w->keys, 0, sizeof(w->keys)); w->mods = 0;
            if (w->on_focus) w->on_focus(w, 0);
            break;
        }
        case XCB_ENTER_NOTIFY: {
            platform_window* w = find(((xcb_enter_notify_event_t*)ev)->event);
            if (w && w->on_enter) w->on_enter(w, 1);
            break;
        }
        case XCB_LEAVE_NOTIFY: {
            platform_window* w = find(((xcb_leave_notify_event_t*)ev)->event);
            if (w && w->on_enter) w->on_enter(w, 0);
            break;
        }
        case XCB_MOTION_NOTIFY: {
            xcb_motion_notify_event_t* e = (void*)ev;
            platform_window* w = find(e->event);
            if (!w) break;
            w->mods = mods_of(e->state);
            if (w->on_cursor) w->on_cursor(w, e->event_x, e->event_y);
            break;
        }
        case XCB_BUTTON_PRESS: case XCB_BUTTON_RELEASE: {
            xcb_button_press_event_t* e = (void*)ev;
            platform_window* w = find(e->event);
            if (!w) break;
            bool press = (ev->response_type & ~0x80) == XCB_BUTTON_PRESS;
            w->mods = mods_of(e->state);
            if (e->detail >= 4 && e->detail <= 7) {
                if (!press) break;
                double dx = e->detail == 6 ? 1 : e->detail == 7 ? -1 : 0;
                double dy = e->detail == 4 ? 1 : e->detail == 5 ? -1 : 0;
                if (w->on_scroll) w->on_scroll(w, dx, dy);
                break;
            }
            int b = e->detail == 1 ? PLATFORM_MOUSE_LEFT : e->detail == 2 ? PLATFORM_MOUSE_MIDDLE :
                    e->detail == 3 ? PLATFORM_MOUSE_RIGHT : e->detail - 5;
            if (w->on_mouse) w->on_mouse(w, b, press ? PLATFORM_PRESS : PLATFORM_RELEASE, w->mods);
            break;
        }
        case XCB_KEY_PRESS: case XCB_KEY_RELEASE: {
            xcb_key_press_event_t* e = (void*)ev;
            platform_window* w = find(e->event);
            if (!w) break;
            bool press = (ev->response_type & ~0x80) == XCB_KEY_PRESS;
            xcb_keysym_t base = keysym_of(e->detail, 0);
            int key = keysym_to_key(base);
            int mods = mods_of(e->state);
            // x autorepeat is a release + press pair at one timestamp: the
            // release is synthetic, so the pair collapses to one repeat
            bool repeat = false;
            if (!press) {
                // the pair's press can still be on the socket, unread:
                // taken as a real release, a held key lets go each repeat
                xcb_generic_event_t* nx = xcb_poll_for_queued_event(g_conn);
                if (!nx) nx = xcb_poll_for_event(g_conn);
                if (nx) {
                    xcb_key_press_event_t* ne = (void*)nx;
                    if ((nx->response_type & ~0x80) == XCB_KEY_PRESS &&
                        ne->detail == e->detail && ne->time == e->time) {
                        free(nx);
                        press = true; repeat = true;
                    } else
                        g_pending = nx;
                }
            }
            int action = !press ? PLATFORM_RELEASE : (repeat || w->keys[key]) ? PLATFORM_REPEAT : PLATFORM_PRESS;
            key_event(w, key, e->detail, action, mods);
            if (press && !(mods & (PLATFORM_MOD_CONTROL | PLATFORM_MOD_SUPER))) {
                int col = (e->state & XCB_MOD_MASK_SHIFT) ? 1 : 0;
                uint32_t cp = keysym_to_unicode(keysym_of(e->detail, col));
                if (cp && w->on_char) w->on_char(w, cp);
            }
            break;
        }
        case XCB_SELECTION_REQUEST: handle_selection_request((void*)ev); break;
        case XCB_SELECTION_CLEAR: {
            platform_window* w = find(((xcb_selection_clear_event_t*)ev)->owner);
            if (w) { free(w->clip_own); w->clip_own = NULL; }
            free(g_clip_png); g_clip_png = NULL; g_clip_png_n = 0;
            break;
        }
        case XCB_MAPPING_NOTIFY:
            fetch_keymap();
            break;
    }
}

// x repeats a held key as a fake release and press; a second key
// pressed between the two ends the repeat on the release, and the held
// key reads as let go. XKB's per-client flag makes repeats presses
// alone (as SDL and other emulators ask): no xkb library, so the two
// requests go out raw
static void detectable_autorepeat(void) {
    static xcb_extension_t xkb = { "XKEYBOARD", 0 };
    const xcb_query_extension_reply_t* ex = xcb_get_extension_data(g_conn, &xkb);
    if (!ex || !ex->present) return;
    // UseExtension 1.0 (minor 0), then PerClientFlags (minor 21)
    struct { uint8_t major, minor; uint16_t len;
             uint16_t want_major, want_minor; } use = { 0, 0, 0, 1, 0 };
    struct { uint8_t major, minor; uint16_t len;
             uint16_t device, pad;
             uint32_t change, value, ctrls, auto_ctrls, auto_values; }
        flags = { 0, 0, 0, 0x0100, 0, 1, 1, 0, 0, 0 };
    struct iovec iov[3];
    xcb_protocol_request_t rq = { 1, &xkb, 0, 0 };
    iov[2].iov_base = &use;   iov[2].iov_len = sizeof use;
    unsigned int sq = xcb_send_request(g_conn, XCB_REQUEST_CHECKED, iov + 2, &rq);
    free(xcb_wait_for_reply(g_conn, sq, NULL));
    rq.opcode = 21;
    iov[2].iov_base = &flags; iov[2].iov_len = sizeof flags;
    sq = xcb_send_request(g_conn, XCB_REQUEST_CHECKED, iov + 2, &rq);
    uint8_t* r = xcb_wait_for_reply(g_conn, sq, NULL);
    // the reply's supported and value masks: bit 0 is the flag
    if (r) fprintf(stderr, "devices: detectable autorepeat %s\n",
                   (r[12] & 1) ? "on" : "refused");
    free(r);
}

bool platform_init(void) {
    g_t0 = now();
    int screen_n;
    g_conn = xcb_connect(NULL, &screen_n);
    if (!g_conn || xcb_connection_has_error(g_conn)) {
        // no x server: the guest draws on the display itself
        if (g_conn) xcb_disconnect(g_conn);
        g_conn = NULL;
        g_kms  = true;
        fprintf(stderr, "devices: no x server, kms mode\n");
        kms_open_inputs();
        fprintf(stderr, "devices: %d evdev inputs\n", g_ev_n);
        return true;
    }
    detectable_autorepeat();
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(g_conn));
    for (int i = 0; i < screen_n; i++) xcb_screen_next(&it);
    g_screen = it.data;
    const xcb_query_extension_reply_t* rr =
        xcb_get_extension_data(g_conn, &xcb_randr_id);
    randr_event = rr && rr->present ? rr->first_event : 0;
    refresh_rate = 0;
    if (randr_event)
        xcb_randr_select_input(g_conn, g_screen->root,
            XCB_RANDR_NOTIFY_MASK_SCREEN_CHANGE |
            XCB_RANDR_NOTIFY_MASK_CRTC_CHANGE |
            XCB_RANDR_NOTIFY_MASK_OUTPUT_CHANGE);
    fetch_keymap();
    A_WM_PROTOCOLS = atom("WM_PROTOCOLS");
    A_WM_DELETE = atom("WM_DELETE_WINDOW");
    A_NET_WM_SYNC_REQUEST = atom("_NET_WM_SYNC_REQUEST");
    A_NET_WM_SYNC_REQUEST_COUNTER = atom("_NET_WM_SYNC_REQUEST_COUNTER");
    A_NET_WM_STATE = atom("_NET_WM_STATE");
    A_NET_WM_STATE_FULLSCREEN = atom("_NET_WM_STATE_FULLSCREEN");
    A_NET_ACTIVE_WINDOW = atom("_NET_ACTIVE_WINDOW");
    A_CLIPBOARD = atom("CLIPBOARD");
    A_UTF8_STRING = atom("UTF8_STRING");
    A_TARGETS = atom("TARGETS");
    A_PLATFORM_SEL = atom("PLATFORM_SELECTION");
    A_PNG = atom("image/png");
    A_XDND_AWARE = atom("XdndAware");
    A_XDND_ENTER = atom("XdndEnter");
    A_XDND_POSITION = atom("XdndPosition");
    A_XDND_STATUS = atom("XdndStatus");
    A_XDND_DROP = atom("XdndDrop");
    A_XDND_FINISHED = atom("XdndFinished");
    A_XDND_SELECTION = atom("XdndSelection");
    A_XDND_ACTION_COPY = atom("XdndActionCopy");
    A_URI_LIST = atom("text/uri-list");
    return true;
}

void platform_terminate(void) {
    for (int i = 0; i < 64; i++) if (g_ev_on[i]) close(g_ev[i]);
    memset(g_ev_on, 0, sizeof g_ev_on);
    g_ev_n = 0;
    if (g_drm_fd >= 0) close(g_drm_fd);
    g_drm_fd = -1;
    free(g_syms);
    if (g_conn) xcb_disconnect(g_conn);
    g_syms = NULL; g_conn = NULL;
}

int platform_run(platform_loop_fn loop, void* ctx) {
    while (loop(ctx)) {}
    return 0;
}

void platform_poll(void) {
    if (g_kms) { kms_poll(); return; }
    xcb_generic_event_t* ev;
    while ((ev = next_event())) { handle(ev); free(ev); }
    xcb_flush(g_conn);
}

platform_window* platform_window_create(int width, int height, const char* title, bool visible) {
    platform_window* w = calloc(1, sizeof(platform_window));
    w->width = width; w->height = height;
    if (g_kms) { // one window: the display; vk sizes it from the mode
        if (g_drm_w > 0) { w->width = g_drm_w; w->height = g_drm_h; }
        w->next = g_windows; g_windows = w;
        return w;
    }
    w->win = xcb_generate_id(g_conn);
    // X leaves the old pixels in place until trinity presents
    uint32_t mask = XCB_CW_BACK_PIXMAP | XCB_CW_BIT_GRAVITY | XCB_CW_EVENT_MASK;
    uint32_t values[3] = { XCB_BACK_PIXMAP_NONE, XCB_GRAVITY_NORTH_WEST,
        XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION |
        /* the implicit button grab reports motion by THIS mask */
        XCB_EVENT_MASK_BUTTON_MOTION | XCB_EVENT_MASK_ENTER_WINDOW |
        XCB_EVENT_MASK_LEAVE_WINDOW | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE };
    xcb_create_window(g_conn, XCB_COPY_FROM_PARENT, w->win, g_screen->root, 0, 0, width, height, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, g_screen->root_visual, mask, values);
    xcb_atom_t protos[2] = { A_WM_DELETE, A_NET_WM_SYNC_REQUEST };
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, A_WM_PROTOCOLS, XCB_ATOM_ATOM, 32, 2, protos);
    // the counter the wm waits on before it shows a resized window
    xcb_sync_initialize(g_conn, XCB_SYNC_MAJOR_VERSION, XCB_SYNC_MINOR_VERSION);
    w->sync_counter = xcb_generate_id(g_conn);
    xcb_sync_int64_t zero = { 0, 0 };
    xcb_sync_create_counter(g_conn, w->sync_counter, zero);
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, A_NET_WM_SYNC_REQUEST_COUNTER,
        XCB_ATOM_CARDINAL, 32, 1, &w->sync_counter);
    // accept file drops (xdnd protocol 5)
    uint32_t xdnd_ver = 5;
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, A_XDND_AWARE, XCB_ATOM_ATOM, 32, 1, &xdnd_ver);
    platform_window_set_title(w, title);
    w->next = g_windows; g_windows = w;
    if (visible) platform_window_show(w);
    xcb_flush(g_conn);
    return w;
}

void platform_window_destroy(platform_window* w) {
    if (!w) return;
    for (platform_window** p = &g_windows; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
    if (!g_kms) {
        if (w->cursor) xcb_free_cursor(g_conn, w->cursor);
        if (w->sync_counter) xcb_sync_destroy_counter(g_conn, w->sync_counter);
        xcb_destroy_window(g_conn, w->win);
        xcb_flush(g_conn);
    }
    free(w->clip); free(w->clip_own);
    free(w);
}

void platform_window_show(platform_window* w) { if (g_kms) return; w->shown = true; xcb_map_window(g_conn, w->win); xcb_flush(g_conn); }

// asked as a pager asks (source 2): GNOME raises and focuses it then,
// where a new window of a program not in front would open behind
void platform_window_raise(platform_window* w) {
    if (g_kms) return;
    xcb_client_message_event_t e = {0};
    e.response_type = XCB_CLIENT_MESSAGE;
    e.format = 32;
    e.window = w->win;
    e.type = A_NET_ACTIVE_WINDOW;
    e.data.data32[0] = 2;
    e.data.data32[1] = XCB_CURRENT_TIME;
    xcb_send_event(g_conn, 0, g_screen->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char*)&e);
    uint32_t above = XCB_STACK_MODE_ABOVE;
    xcb_configure_window(g_conn, w->win, XCB_CONFIG_WINDOW_STACK_MODE, &above);
    xcb_flush(g_conn);
}
void platform_window_hide(platform_window* w) { if (g_kms) return; xcb_unmap_window(g_conn, w->win); xcb_flush(g_conn); }
// a frame of pw x ph went out: a resize the wm waits on is answered
// once the frame is the window's size
void platform_window_presented(platform_window* w, int pw, int ph) {
    if (g_kms || !w || !w->sync_owed) return;
    if (pw != w->width || ph != w->height) return;
    xcb_sync_int64_t v = { (int32_t)(w->sync_value >> 32),
                           (uint32_t)(w->sync_value & 0xffffffffu) };
    xcb_sync_set_counter(g_conn, w->sync_counter, v);
    xcb_flush(g_conn);
    w->sync_owed = false;
}

static int refresh_hz_query(void);

// RandR notifies us when the display changes.
int  platform_window_refresh_hz(platform_window* w) {
    if (g_kms) return g_drm_mode.vrefresh > 0 ? (int)g_drm_mode.vrefresh : 60;
    if (!randr_event) return 60;
    if (!refresh_rate) refresh_rate = refresh_hz_query();
    return refresh_rate;
}

static int refresh_hz_query(void) {
    xcb_randr_get_screen_resources_current_reply_t* res =
        xcb_randr_get_screen_resources_current_reply(g_conn,
            xcb_randr_get_screen_resources_current(g_conn, g_screen->root), NULL);
    if (!res) return 60;
    int best = 0;
    xcb_randr_crtc_t*      crtcs  = xcb_randr_get_screen_resources_current_crtcs(res);
    int                    ncrtc  = xcb_randr_get_screen_resources_current_crtcs_length(res);
    xcb_randr_mode_info_t* modes  = xcb_randr_get_screen_resources_current_modes(res);
    int                    nmodes = xcb_randr_get_screen_resources_current_modes_length(res);
    for (int i = 0; i < ncrtc; i++) {
        xcb_randr_get_crtc_info_reply_t* ci = xcb_randr_get_crtc_info_reply(g_conn,
            xcb_randr_get_crtc_info(g_conn, crtcs[i], res->config_timestamp), NULL);
        if (!ci) continue;
        for (int m = 0; ci->mode && m < nmodes; m++) {
            if (modes[m].id != ci->mode || !modes[m].htotal || !modes[m].vtotal) continue;
            int hz = (int)((double)modes[m].dot_clock / ((double)modes[m].htotal * modes[m].vtotal) + 0.5);
            if (hz > best) best = hz;
        }
        free(ci);
    }
    free(res);
    return best > 0 ? best : 60;
}

// the crtc holding the window's middle, else the first lit one
void platform_screen_rect(platform_window* w, int* x, int* y, int* width, int* height) {
    *x = *y = 0;
    *width = w->width; *height = w->height;
    if (g_kms) { if (g_drm_w > 0) { *width = g_drm_w; *height = g_drm_h; } return; }
    if (w->output_known) {
        *x = w->output_x; *y = w->output_y;
        *width = w->output_w; *height = w->output_h;
        return;
    }
    *width = g_screen->width_in_pixels; *height = g_screen->height_in_pixels;
    if (!randr_event) return;
    int wx = 0, wy = 0;
    platform_window_get_pos(w, &wx, &wy);
    int cx = wx + w->width / 2, cy = wy + w->height / 2;
    xcb_randr_get_screen_resources_current_reply_t* res =
        xcb_randr_get_screen_resources_current_reply(g_conn,
            xcb_randr_get_screen_resources_current(g_conn, g_screen->root), NULL);
    if (!res) return;
    xcb_randr_crtc_t* crtcs = xcb_randr_get_screen_resources_current_crtcs(res);
    int ncrtc = xcb_randr_get_screen_resources_current_crtcs_length(res);
    bool lit = false, in = false;
    for (int i = 0; i < ncrtc && !in; i++) {
        xcb_randr_get_crtc_info_reply_t* ci = xcb_randr_get_crtc_info_reply(g_conn,
            xcb_randr_get_crtc_info(g_conn, crtcs[i], res->config_timestamp), NULL);
        if (!ci) continue;
        if (ci->mode && ci->width && ci->height) {
            in = cx >= ci->x && cx < ci->x + ci->width
              && cy >= ci->y && cy < ci->y + ci->height;
            if (in || !lit) {
                *x = ci->x; *y = ci->y; *width = ci->width; *height = ci->height;
            }
            lit = true;
        }
        free(ci);
    }
    free(res);
    if (lit && w->position_known) {
        w->output_x = *x; w->output_y = *y;
        w->output_w = *width; w->output_h = *height;
        w->output_known = true;
    }
}

void platform_window_set_title(platform_window* w, const char* t) {
    if (g_kms) return;
    if (!t) t = "";
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, XCB_ATOM_WM_NAME, A_UTF8_STRING, 8, strlen(t), t);
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, atom("_NET_WM_NAME"), A_UTF8_STRING, 8, strlen(t), t);
    xcb_flush(g_conn);
}

// WM_NORMAL_HINTS: min = max = the current size, or no limits
void platform_window_set_resizable(platform_window* w, bool on) {
    if (g_kms) return;
    uint32_t h[18] = { 0 };
    if (!on) {
        h[0] = (1 << 4) | (1 << 5); // PMinSize | PMaxSize
        h[5] = h[7] = (uint32_t)w->width;
        h[6] = h[8] = (uint32_t)w->height;
    }
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, XCB_ATOM_WM_NORMAL_HINTS,
        XCB_ATOM_WM_SIZE_HINTS, 32, 18, h);
    xcb_flush(g_conn);
}

void platform_window_set_size(platform_window* w, int width, int height) {
    if (g_kms) { // the display mode decides its size
        if (w->on_size) w->on_size(w, w->width, w->height);
        return;
    }
    uint32_t v[2] = { width, height };
    w->output_known = false;
    xcb_configure_window(g_conn, w->win, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, v);
    xcb_flush(g_conn);
}

void platform_window_get_size(platform_window* w, int* width, int* height) {
    if (width) *width = w->width; if (height) *height = w->height;
}
void platform_window_get_framebuffer(platform_window* w, int* width, int* height) {
    platform_window_get_size(w, width, height);
}
// the screen's density: its pixels a point (kms; a window's is 1).
// sizes stay pixels; the pointer is in points
float platform_window_scale(platform_window* w) { return g_kms ? g_kms_scale : 1.0f; }

void platform_window_get_pos(platform_window* w, int* x, int* y) {
    if (g_kms) { if (x) *x = 0; if (y) *y = 0; return; }
    if (!w->position_known) {
        xcb_translate_coordinates_reply_t* r = xcb_translate_coordinates_reply(g_conn,
            xcb_translate_coordinates(g_conn, w->win, g_screen->root, 0, 0), NULL);
        if (r) {
            w->x = r->dst_x; w->y = r->dst_y;
            w->position_known = true;
            free(r);
        }
    }
    if (x) *x = w->x; if (y) *y = w->y;
}

void platform_window_set_pos(platform_window* w, int x, int y) {
    if (g_kms) return;
    uint32_t v[2] = { x, y };
    w->position_known = w->output_known = false;
    xcb_configure_window(g_conn, w->win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, v);
    xcb_flush(g_conn);
}

void platform_window_set_aspect(platform_window* w, int num, int den) {
    w->aspect_num = num; w->aspect_den = den;
    if (g_kms) return;
    // WM_NORMAL_HINTS: flags(PAspect=0x80) .. min_aspect, max_aspect at [11..14]
    uint32_t hints[18] = {0};
    hints[0] = 0x80;
    hints[11] = num; hints[12] = den; hints[13] = num; hints[14] = den;
    xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, XCB_ATOM_WM_NORMAL_HINTS,
        XCB_ATOM_WM_SIZE_HINTS, 32, 18, hints);
    xcb_flush(g_conn);
}

void platform_window_set_fullscreen(platform_window* w, bool on) {
    if (g_kms) { w->fullscreen = on; return; }
    w->fullscreen = on;
    // not yet mapped: the wm reads the state at the map, not a message
    if (!w->shown) {
        if (on) xcb_change_property(g_conn, XCB_PROP_MODE_REPLACE, w->win, A_NET_WM_STATE,
                    XCB_ATOM_ATOM, 32, 1, &A_NET_WM_STATE_FULLSCREEN);
        else    xcb_delete_property(g_conn, w->win, A_NET_WM_STATE);
        xcb_flush(g_conn);
        return;
    }
    xcb_client_message_event_t e = {0};
    e.response_type = XCB_CLIENT_MESSAGE;
    e.format = 32;
    e.window = w->win;
    e.type = A_NET_WM_STATE;
    e.data.data32[0] = on ? 1 : 0;
    e.data.data32[1] = A_NET_WM_STATE_FULLSCREEN;
    xcb_send_event(g_conn, 0, g_screen->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char*)&e);
    xcb_flush(g_conn);
    w->fullscreen = on;
}

void platform_window_safe_area(platform_window* w, int* t, int* l, int* b, int* r) {
    if (t) *t = 0; if (l) *l = 0; if (b) *b = 0; if (r) *r = 0;
}

void platform_window_native(platform_window* w, platform_native* out) {
    out->kind = g_kms ? PLATFORM_NATIVE_KMS : PLATFORM_NATIVE_XCB;
    out->a = g_conn;
    out->b = NULL;
    out->window = g_kms ? g_drm_conn : w->win;
    out->fd = g_drm_fd;
}

void platform_set_cursor(platform_window* w, int kind) {
    if (g_kms) return;
    // core cursor font glyphs: 108 sb_h_double_arrow, 116 sb_v_double_arrow, 152 xterm, 60 hand2,
    // 14 bottom_right_corner, 12 bottom_left_corner
    int glyph = kind == PLATFORM_CURSOR_HRESIZE ? 108 : kind == PLATFORM_CURSOR_VRESIZE ? 116 :
                kind == PLATFORM_CURSOR_IBEAM ? 152 : kind == PLATFORM_CURSOR_HAND ? 60 :
                kind == PLATFORM_CURSOR_DRESIZE ? 14 : kind == PLATFORM_CURSOR_ARESIZE ? 12 : -1;
    if (w->cursor) { xcb_free_cursor(g_conn, w->cursor); w->cursor = 0; }
    if (glyph >= 0) {
        xcb_font_t font = xcb_generate_id(g_conn);
        xcb_open_font(g_conn, font, 6, "cursor");
        w->cursor = xcb_generate_id(g_conn);
        xcb_create_glyph_cursor(g_conn, w->cursor, font, font, glyph, glyph + 1, 0, 0, 0, 0xffff, 0xffff, 0xffff);
        xcb_close_font(g_conn, font);
    }
    uint32_t v = w->blank ? w->blank : w->cursor;
    xcb_change_window_attributes(g_conn, w->win, XCB_CW_CURSOR, &v);
    xcb_flush(g_conn);
}

void platform_cursor_lock(platform_window* w, int on) {
    if (g_kms) return;
    if (w->blank) { xcb_free_cursor(g_conn, w->blank); w->blank = 0; }
    if (on) {
        xcb_pixmap_t pm = xcb_generate_id(g_conn);
        xcb_create_pixmap(g_conn, 1, pm, w->win, 1, 1);
        w->blank = xcb_generate_id(g_conn);
        xcb_create_cursor(g_conn, w->blank, pm, pm, 0, 0, 0, 0, 0, 0, 0, 0);
        xcb_free_pixmap(g_conn, pm);
    }
    uint32_t v = w->blank ? w->blank : w->cursor;
    xcb_change_window_attributes(g_conn, w->win, XCB_CW_CURSOR, &v);
    xcb_flush(g_conn);
}

void platform_warp_cursor(platform_window* w, int x, int y) {
    if (g_kms) return;
    xcb_warp_pointer(g_conn, XCB_NONE, w->win, 0, 0, 0, 0, (int16_t)x, (int16_t)y);
    xcb_flush(g_conn);
}

/* 'default' is the input the sound server (pipewire/pulse) has selected */
static snd_pcm_t* g_mic;
bool platform_mic_open(int* rate) {
    if (g_mic) return true;
    if (snd_pcm_open(&g_mic, "default", SND_PCM_STREAM_CAPTURE, 0) < 0) return false;
    snd_pcm_hw_params_t* hw;
    snd_pcm_hw_params_malloc(&hw);
    snd_pcm_hw_params_any(g_mic, hw);
    snd_pcm_hw_params_set_access(g_mic, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(g_mic, hw, SND_PCM_FORMAT_S16_LE);
    snd_pcm_hw_params_set_channels(g_mic, hw, 1);
    unsigned r = 48000; int dir = 0;
    snd_pcm_hw_params_set_rate_near(g_mic, hw, &r, &dir);
    int rc = snd_pcm_hw_params(g_mic, hw);
    snd_pcm_hw_params_free(hw);
    if (rc < 0) { snd_pcm_close(g_mic); g_mic = NULL; return false; }
    *rate = (int)r;
    return true;
}
int platform_mic_read(int16_t* out, int frames) {
    if (!g_mic) return -1;
    int got = (int)snd_pcm_readi(g_mic, out, frames);
    if (got < 0) { snd_pcm_prepare(g_mic); return 0; }
    return got;
}
void platform_mic_close(void) {
    if (!g_mic) return;
    snd_pcm_close(g_mic);
    g_mic = NULL;
}

static int   shared_clip_put(int kind, const void* data, int n);
static char* shared_clip_get(int kind, int* n);

void platform_set_clipboard(platform_window* w, const char* text) {
    shared_clip_put(1, text ? text : "", text ? (int)strlen(text) : 0);
    free(w->clip_own);
    w->clip_own = strdup(text ? text : "");
    free(g_clip_png); g_clip_png = NULL; g_clip_png_n = 0;
    if (g_kms) return;
    xcb_set_selection_owner(g_conn, w->win, A_CLIPBOARD, XCB_CURRENT_TIME);
    xcb_flush(g_conn);
}

const char* platform_get_clipboard(platform_window* w) {
    free(w->clip); w->clip = NULL;
    // orbiter-os: the shared clipboard, whoever copied
    if (g_kms) {
        int n = 0;
        w->clip = shared_clip_get(1, &n);
        if (w->clip) return w->clip;
    }
    if (w->clip_own) { w->clip = strdup(w->clip_own); return w->clip; }
    if (g_kms) return NULL;
    xcb_convert_selection(g_conn, w->win, A_CLIPBOARD, A_UTF8_STRING, A_PLATFORM_SEL, XCB_CURRENT_TIME);
    xcb_flush(g_conn);
    double t0 = now();
    while (now() - t0 < 0.5) {
        xcb_generic_event_t* ev = next_event();
        if (!ev) { usleep(1000); continue; }
        if ((ev->response_type & ~0x80) == XCB_SELECTION_NOTIFY) {
            xcb_selection_notify_event_t* n = (void*)ev;
            if (n->property != XCB_NONE) {
                xcb_get_property_reply_t* r = xcb_get_property_reply(g_conn,
                    xcb_get_property(g_conn, 1, w->win, A_PLATFORM_SEL, XCB_ATOM_ANY, 0, 1 << 20), NULL);
                if (r) {
                    int len = xcb_get_property_value_length(r);
                    w->clip = malloc(len + 1);
                    memcpy(w->clip, xcb_get_property_value(r), len);
                    w->clip[len] = 0;
                    free(r);
                }
            }
            free(ev);
            break;
        }
        handle(ev);
        free(ev);
    }
    return w->clip;
}

void platform_set_clipboard_png(platform_window* w, const uint8_t* data, int n) {
    shared_clip_put(2, data, n);
    free(g_clip_png);
    g_clip_png = malloc(n > 0 ? n : 1);
    memcpy(g_clip_png, data, n);
    g_clip_png_n = n;
    free(w->clip_own); w->clip_own = NULL;
    if (g_kms) return;
    xcb_set_selection_owner(g_conn, w->win, A_CLIPBOARD, XCB_CURRENT_TIME);
    xcb_flush(g_conn);
}

const uint8_t* platform_get_clipboard_png(platform_window* w, int* n) {
    *n = 0;
    free(g_png_got); g_png_got = NULL; g_png_got_n = 0;
    if (g_kms) {
        int sn = 0;
        g_png_got = (uint8_t*)shared_clip_get(2, &sn);
        if (g_png_got) { *n = g_png_got_n = sn; return g_png_got; }
        // the shared clipboard holds text now: no picture
        int tn = 0;
        char* tx = shared_clip_get(1, &tn);
        if (tx) { free(tx); return NULL; }
    }
    if (g_clip_png) {
        g_png_got = malloc(g_clip_png_n);
        memcpy(g_png_got, g_clip_png, g_clip_png_n);
        *n = g_png_got_n = g_clip_png_n;
        return g_png_got;
    }
    if (g_kms || w->clip_own) return NULL;
    xcb_convert_selection(g_conn, w->win, A_CLIPBOARD, A_PNG, A_PLATFORM_SEL, XCB_CURRENT_TIME);
    xcb_flush(g_conn);
    double t0 = now();
    while (now() - t0 < 0.5) {
        xcb_generic_event_t* ev = next_event();
        if (!ev) { usleep(1000); continue; }
        if ((ev->response_type & ~0x80) == XCB_SELECTION_NOTIFY) {
            xcb_selection_notify_event_t* sn = (void*)ev;
            if (sn->property != XCB_NONE) {
                xcb_get_property_reply_t* r = xcb_get_property_reply(g_conn,
                    xcb_get_property(g_conn, 1, w->win, A_PLATFORM_SEL, XCB_ATOM_ANY, 0, 1 << 24), NULL);
                // a large picture comes as INCR: not read
                if (r && r->type == A_PNG) {
                    int len = xcb_get_property_value_length(r);
                    g_png_got = malloc(len > 0 ? len : 1);
                    memcpy(g_png_got, xcb_get_property_value(r), len);
                    g_png_got_n = len;
                }
                free(r);
            }
            free(ev);
            break;
        }
        handle(ev);
        free(ev);
    }
    *n = g_png_got_n;
    return g_png_got;
}

void platform_show_keyboard(platform_window* w, bool show) {}

// Raw indices stay stable for saved emulator bindings.
static bool    g_js_gamepad[16];
static int     g_js_control[16][32];
static int     g_js_hat_x[16], g_js_hat_y[16];
static int     g_js_fd[16];
static bool    g_js_open[16];
static uint8_t g_js_buttons[16][32];
static float   g_js_axes[16][16];
static uint8_t g_js_hats[16][1];
static int     g_js_nb[16], g_js_na[16];

static double  g_js_try[16];

// Match the button order of XInput and GameController.
static int pad_control(unsigned code) {
    switch (code) {
    case BTN_SOUTH: return 0;
    case BTN_EAST: return 1;
    case BTN_NORTH: return 2;
    case BTN_WEST: return 3;
    case BTN_TL: return 4;
    case BTN_TR: return 5;
    case BTN_SELECT: return 6;
    case BTN_START: return 7;
    case BTN_MODE: return 8;
    case BTN_THUMBL: return 9;
    case BTN_THUMBR: return 10;
    case BTN_DPAD_UP: return 2000;
    case BTN_DPAD_RIGHT: return 2001;
    case BTN_DPAD_DOWN: return 2002;
    case BTN_DPAD_LEFT: return 2003;
    default: return -1;
    }
}

static void js_layout(int j, int fd) {
    char name[128] = {0};
    uint16_t keys[KEY_MAX - BTN_MISC + 1] = {0};
    uint8_t axes[ABS_CNT] = {0};
    ioctl(fd, JSIOCGNAME(sizeof name - 1), name);
    ioctl(fd, JSIOCGBTNMAP, keys);
    ioctl(fd, JSIOCGAXMAP, axes);
    g_js_hat_x[j] = g_js_hat_y[j] = -1;
    for (int i = 0; i < g_js_na[j]; i++) {
        if (axes[i] == ABS_HAT0X) g_js_hat_x[j] = i;
        if (axes[i] == ABS_HAT0Y) g_js_hat_y[j] = i;
    }
    bool mapped = false;
    for (int i = 0; i < g_js_nb[j]; i++)
        if (keys[i] >= BTN_GAMEPAD && keys[i] < BTN_DIGI)
            mapped = true;
    // Some USB pads report only joystick buttons.
    g_js_gamepad[j] = mapped || strcasestr(name, "gamepad")
        || strcasestr(name, "game pad") || strcasestr(name, "joypad");
    bool snes = strcasestr(name, "SWITCH CO.,LTD. USB Gamepad")
        && g_js_na[j] == 2 && g_js_nb[j] == 10;
    static const int layout[] = {2, 0, 1, 3, -1, -1, 4, 5, 6, 7};
    for (int i = 0; i < g_js_nb[j]; i++)
        g_js_control[j][i] = snes ? layout[i]
            : mapped ? pad_control(keys[i]) : i;
}

bool platform_joystick_gamepad(int j) {
    return j >= 0 && j < 16 && g_js_gamepad[j];
}

int platform_joystick_control(int j, int button) {
    if (j < 0 || j >= 16 || button < 0 || button >= g_js_nb[j])
        return button;
    return g_js_control[j][button];
}

static bool js_open(int j) {
    if (j < 0 || j >= 16) return false;
    if (g_js_open[j]) return true;
    // a missing pad: looked for again once a second, not each call
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    double now = ts.tv_sec + ts.tv_nsec * 1e-9;
    if (g_js_try[j] > 0 && now - g_js_try[j] < 1.0) return false;
    g_js_try[j] = now;
    char p[32]; snprintf(p, sizeof p, "/dev/input/js%d", j);
    int fd = open(p, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return false;
    uint8_t n = 0;
    ioctl(fd, JSIOCGBUTTONS, &n); g_js_nb[j] = n > 32 ? 32 : n;
    ioctl(fd, JSIOCGAXES, &n);    g_js_na[j] = n > 16 ? 16 : n;
    js_layout(j, fd);
    g_js_fd[j] = fd; g_js_open[j] = true;
    return true;
}

static bool js_pump(int j) {
    if (!js_open(j)) return false;
    struct js_event e;
    for (;;) {
        ssize_t size = read(g_js_fd[j], &e, sizeof e);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && errno == EAGAIN) break;
        if (size != sizeof e) {
            close(g_js_fd[j]);
            g_js_open[j] = false;
            memset(g_js_buttons[j], 0, sizeof g_js_buttons[j]);
            memset(g_js_axes[j], 0, sizeof g_js_axes[j]);
            g_js_hats[j][0] = 0;
            return false;
        }
        int t = e.type & ~JS_EVENT_INIT;
        if (t == JS_EVENT_BUTTON && e.number < 32)
            g_js_buttons[j][e.number] = e.value != 0;
        if (t == JS_EVENT_AXIS && e.number < 16)
            g_js_axes[j][e.number] = e.value / 32767.f;
    }
    int x = g_js_hat_x[j], y = g_js_hat_y[j];
    float hx = x >= 0 ? g_js_axes[j][x] : 0;
    float hy = y >= 0 ? g_js_axes[j][y] : 0;
    g_js_hats[j][0] = (hy < -0.5 ? 1 : 0) | (hx > 0.5 ? 2 : 0)
        | (hy > 0.5 ? 4 : 0) | (hx < -0.5 ? 8 : 0);
    return true;
}

bool platform_joystick_present(int j) { return js_pump(j); }
// All three reads use the same poll of the device.
static bool js_ready(int j) {
    return j >= 0 && j < 16 && g_js_open[j];
}

const uint8_t* platform_joystick_buttons(int j, int* n) {
    *n = js_ready(j) ? g_js_nb[j] : 0;
    return *n ? g_js_buttons[j] : NULL;
}

const float* platform_joystick_axes(int j, int* n) {
    *n = js_ready(j) ? g_js_na[j] : 0;
    return *n ? g_js_axes[j] : NULL;
}

const uint8_t* platform_joystick_hats(int j, int* n) {
    *n = js_ready(j) && g_js_hat_x[j] >= 0 && g_js_hat_y[j] >= 0;
    return *n ? g_js_hats[j] : NULL;
}
// the phone's vibration motor: an input device that only rumbles
// (a game pad, which has keys and axes too, is never taken for it)
static int    g_ff_fd = -1;
static int    g_ff_id = -1;
static int    g_ff_ms, g_ff_mag;
static double g_ff_seek = -10.0;

static bool ff_bit(const unsigned long* bits, int b) {
    int w = 8 * (int)sizeof(long);
    return (bits[b / w] >> (b % w)) & 1;
}

static void ff_find(void) {
    for (int i = 0; i < 64 && g_ff_fd < 0; i++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long ev[1] = {0};
        unsigned long ff[(FF_MAX + 64) / 64] = {0};
        bool only = ioctl(fd, EVIOCGBIT(0, sizeof ev), ev) >= 0 &&
            ff_bit(ev, EV_FF) && !ff_bit(ev, EV_KEY) && !ff_bit(ev, EV_ABS);
        if (only && ioctl(fd, EVIOCGBIT(EV_FF, sizeof ff), ff) >= 0 &&
            ff_bit(ff, FF_RUMBLE)) {
            char name[128] = "";
            ioctl(fd, EVIOCGNAME(sizeof name), name);
            fprintf(stderr, "devices: haptics on event%d %s\n", i, name);
            g_ff_fd = fd;
        } else close(fd);
    }
}

// a pulse of ms at a strength 0..1; 0 when there is no motor
int platform_haptic(int ms, float strength) {
    if (g_ff_fd < 0) {
        // a motor's driver may load after we start: look again now
        // and then
        double t = now();
        if (t - g_ff_seek < 5.0) return 0;
        g_ff_seek = t;
        ff_find();
        if (g_ff_fd < 0) return 0;
    }
    if (ms <= 0 || strength <= 0) return 0;
    if (strength > 1) strength = 1;
    int mag = (int)(strength * 0xffff);
    if (g_ff_id < 0 || ms != g_ff_ms || mag != g_ff_mag) {
        struct ff_effect fx;
        memset(&fx, 0, sizeof fx);
        fx.type = FF_RUMBLE;
        fx.id = g_ff_id;
        fx.replay.length = ms;
        fx.u.rumble.strong_magnitude = mag;
        fx.u.rumble.weak_magnitude = mag;
        if (ioctl(g_ff_fd, EVIOCSFF, &fx) < 0) return 0;
        g_ff_id = fx.id;
        g_ff_ms = ms;
        g_ff_mag = mag;
    }
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = EV_FF;
    e.code = g_ff_id;
    e.value = 1;
    return write(g_ff_fd, &e, sizeof e) == (ssize_t)sizeof e;
}

bool platform_motion(float* accel, float* gyro) { return false; }
int platform_orientation(void) { return 0; }
/* the machine id stands in for the phone's unique identifier */
const char* platform_device_id(void) {
    static char id[64];
    if (!id[0]) {
        FILE* f = fopen("/etc/machine-id", "r");
        if (f) { if (!fgets(id, sizeof id, f)) id[0] = 0; fclose(f); }
        size_t n = strlen(id);
        while (n && (id[n - 1] == '\n' || id[n - 1] == '\r')) id[--n] = 0;
    }
    return id;
}
bool platform_peer_start(const char* service) { return false; }
void platform_peer_stop(void) {}
bool platform_peer_connected(void) { return false; }
const char* platform_peer_name(void) { return ""; }
void platform_peer_send(const void* data, int len, bool reliable) {}
int platform_peer_poll(void* out, int max) { return 0; }
#endif

#if !defined(__APPLE__)
void  platform_window_set_user (platform_window* w, void* u) { w->user = u; }
void* platform_window_get_user (platform_window* w)          { return w->user; }
int   platform_get_key  (platform_window* w, int key) {
    return (key >= 0 && key <= PLATFORM_KEY_LAST && w->keys[key]) ? PLATFORM_PRESS : PLATFORM_RELEASE;
}
int   platform_get_mods (platform_window* w) { return w->mods; }
bool  platform_window_should_close(platform_window* w) { return w->should_close; }
bool  platform_window_fullscreen  (platform_window* w) { return w->fullscreen; }
void platform_set_key_callback    (platform_window* w, platform_key_fn f)    { w->on_key = f; }
void platform_set_char_callback   (platform_window* w, platform_char_fn f)   { w->on_char = f; }
void platform_set_mouse_callback  (platform_window* w, platform_mouse_fn f)  { w->on_mouse = f; }
void platform_set_cursor_callback (platform_window* w, platform_cursor_fn f) { w->on_cursor = f; }
void platform_set_enter_callback  (platform_window* w, platform_enter_fn f)  { w->on_enter = f; }
void platform_set_scroll_callback (platform_window* w, platform_scroll_fn f) { w->on_scroll = f; }
void platform_set_drop_callback   (platform_window* w, platform_drop_fn f)   { w->on_drop = f; }
void platform_set_size_callback   (platform_window* w, platform_size_fn f)   { w->on_size = f; }
void platform_set_touch_callback  (platform_window* w, platform_touch_fn f)  { w->on_touch = f; }
void platform_set_focus_callback  (platform_window* w, platform_focus_fn f)  { w->on_focus = f; }
#endif

// the app hosting channel, shared by every process silver-host spawns
#if defined(_WIN32)
#define HOST_API __attribute__((dllexport))
// windows: no hosting; each call reports "nothing there"
HOST_API void host_dictate_set(int v)                            { }
HOST_API void host_live_set(int v)                               { }
HOST_API int  host_slot(void)                                    { return 0; }
HOST_API void host_post(int r, int t, int a, int b, int c)       { }
HOST_API int  host_poll(int r)                                   { return 0; }
HOST_API void host_post2(int s, int r, int t, int a, int b, int c) { }
HOST_API int  host_poll2(int s, int r)                           { return 0; }
HOST_API int  host_pa(void)                                      { return 0; }
HOST_API int  host_pb(void)                                      { return 0; }
HOST_API int  host_pc(void)                                      { return 0; }
HOST_API void host_audio_put(int s, const int16_t* p, int f, int r, int c) { }
HOST_API int  host_audio_take(int s, int16_t* o, int m)          { return 0; }
HOST_API int  host_audio_rate(int s)                             { return 0; }
HOST_API int  host_audio_played(int s)                           { return 0; }
HOST_API void host_audio_pace(int s, int l)                      { }
HOST_API void host_audio_play_set(int s, int on)                 { }
HOST_API int  host_audio_play_take(int s, int16_t* o, int m)     { return 0; }
HOST_API void host_audio_player_start(int s)                     { }
HOST_API void host_audio_player_stop(int s)                      { }
// the mixer ones too: their stubs sit in the linux branch's else,
// which windows never reaches
HOST_API int  host_master_get(float* vol, int* muted)            { return 0; }
HOST_API int  host_master_set(float vol, int muted)              { return 0; }
HOST_API int  host_capture_get(float* vol, int* muted)           { return 0; }
HOST_API int  host_capture_set(float vol, int muted)             { return 0; }
HOST_API int  host_audio_scope(int slot, float* out, int n)      { return 0; }
HOST_API void host_tex_publish(int s, int sd, int f0, int f1, int w, int h, int f) { }
HOST_API int  host_tex_gen(int s, int sd)                        { return 0; }
HOST_API void host_tex_clear(int s, int sd)                      { }
HOST_API void host_tex_flip(int s, int sd, int fr)               { }
HOST_API void host_tex_flip_used(int s, int sd, int fr, int w, int h) { }
HOST_API int  host_tex_used(int s, int sd, int wh, int* w, int* h) { return 0; }
HOST_API int  host_tex_front(int s, int sd)                      { return -1; }
HOST_API int  host_tex_pull(int s, int sd, int wh, int* w, int* h, int* f) { return -1; }
HOST_API int  host_app_request(const char* nm, int f)            { return -1; }
HOST_API int  host_app_share(int s, const char* p, int rw)        { return 0; }
HOST_API int  host_app_flags(int s)                              { return 0; }
HOST_API int  host_app_state(int s)                              { return 0; }
HOST_API int  host_app_pid(int s)                                { return 0; }
HOST_API int  host_app_count(void)                               { return 0; }
HOST_API int  host_app_name(int s, char* o, int c)               { return 0; }
HOST_API void host_app_stop(int s)                               { }
HOST_API int  host_app_verdict(int s)                            { return 0; }
HOST_API void host_app_pause(int s)                              { }
HOST_API void host_app_resume(int s)                             { }
#else
#define HOST_API
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
// ===========================================================================
// the app hosting channel. ONE anonymous memfd (RAM-backed, no filesystem
// name, no socket, no file — EVER) created by silver-host and inherited by
// every process it spawns (SILVER_SHM_FD). it holds a table of app slots;
// each slot is two SPSC message rings plus two shared-texture descriptors.
//
// pixels never cross the channel. every app already renders into its screen
// texture; when hosted, that texture is allocated as an exportable dma-buf
// and the descriptor below names its fd. a consumer duplicates the fd out of
// the publisher with pidfd_getfd and imports the SAME GPU memory as a
// VkImage. no copies, no broker, no per-frame traffic — just the texture.
// this struct layout MIRRORS silver-host.c — keep the two in lockstep.
// ===========================================================================
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdint.h>
#include <sys/syscall.h>
#ifdef __linux__
#include <errno.h>
#include <linux/futex.h>
#include <sys/prctl.h>
#include <time.h>
#endif

enum {
    HM_NONE    = 0,
    HM_DICTATE = 1,   // app->ide     a=state (0 idle,1 rec,2 cancel)
    HM_LIVE    = 2,   // ide->app     a=0/1 mic live (button blue)
    HM_PRESS   = 3,   //              a=x b=y c=button
    HM_RELEASE = 4,   //              a=x b=y c=button
    HM_MOVE    = 5,   //              a=x b=y
    HM_KEY     = 6,   //              a=unicode b=state c=mods
    HM_TEXT    = 7,   //              a=codepoint
    HM_RESIZE  = 9,   //              a=w b=h (render at this size)
    HM_CLOSE   = 10,  // either       overlay/pane closed
    HM_FRAME   = 13   // host asks the pane for its next frame
};

#define HM_SLOTS  1024
#define HOST_TEX  10
#define HOST_AUDIO 49152       // stereo frames of sound per slot (~1 s at 48 kHz)
typedef struct { int32_t type, a, b, c; } HostMsg;
typedef struct { volatile uint32_t head, tail; HostMsg m[HM_SLOTS]; } HostRing;
// a cross-process shared Vulkan surface: TWO textures + a front index, so a
// consumer always samples a COMPLETE frame while the producer fills the
// other (single-texture sharing tears — the consumer catches the clear).
// fds are dma-buf fd NUMBERS valid in the publisher (pid); consumers
// duplicate them via pidfd_getfd. gen bumps on every (re)publish — a
// texture too small makes new ones, new fds, a new gen. front flips per
// finished frame; used_w / used_h: the frame each holds, at its top left
typedef struct {
    volatile int32_t pid, fd0, fd1, front, gen, width, height, format;
    volatile int32_t used_w[2], used_h[2];
} SharedTex;
typedef struct {
    HostRing  to_ide;      // toward the ide/consumer side
    HostRing  to_app;      // toward the app side (input, resize, close)
    // 0 = the app's screen, 1 = orbiter's overlay, 2.. = one per instrument
    SharedTex tex[HOST_TEX];
    // the app's sound as it plays (AudioOut tees every write): stereo i16 at
    // audio_rate, so a recording on the ide side carries the pane's audio.
    // SPSC; the producer never waits, a lagging reader skips to the newest
    volatile int32_t  audio_rate;
    volatile uint32_t audio_w, audio_r;
    // orbiter plays the ring: its read index, and 1 while it plays
    volatile uint32_t audio_p;
    volatile int32_t  audio_play;
    int16_t  audio[HOST_AUDIO * 2];
    volatile int32_t app_pid;   // process bound to this slot
    volatile int32_t state;     // 0 free, 1 spawn requested, 2 live, 3 exited
    volatile int32_t verdict;   // 0 unset, >0 exit code+1, <0 -signal, -1000 build failed
    volatile int32_t flags;     // launch flags (silver-host's HOST_APP_*); never in the name
    char name[1024];            // "module [flags] [default-arg]" silver-host spawns
    // a share asked of the supervisor: the path, writable or not;
    // state 0 none, 1 asked, 2 mounted, 3 failed
    char share[4096];
    volatile int32_t share_rw, share_state;
} HostApp;
#define HOST_CLIP (8 << 20)     // the system clipboard's bytes
typedef struct {
    volatile int32_t host_pid;  // supervising silver-host; spawn asks signal it
    // the slots the block holds: it only grows (twice, when all are taken)
    volatile int32_t slots;
    // the one clipboard every app shares (orbiter-os has no X server):
    // seq odd while written; kind 1 text, 2 png; n its bytes
    volatile uint32_t clip_seq;
    volatile int32_t  clip_kind, clip_n;
    char clip[HOST_CLIP];
    HostApp app[];
} HostShared;
// addresses kept for the block: a slot never moves as it grows
#define HOST_RESERVE ((size_t)1 << 36)

// the block's bytes for n slots, in 64 KB steps
static size_t hs_bytes(int n) {
    size_t b = sizeof(HostShared) + (size_t)n * sizeof(HostApp);
    return (b + 65535) & ~(size_t)65535;
}

static HostShared* g_hs = 0;
static int    g_hs_fd = -1;
static size_t g_hs_mapped = 0;
static HostShared* host_shared(void) {
    if (g_hs) return g_hs;
    // NO file. silver-host created an anonymous memfd, sized it, and handed
    // us the fd by inheritance — its number is in SILVER_SHM_FD.
    const char* fds = getenv("SILVER_SHM_FD");
    if (!fds || !*fds) return 0;
    int fd = atoi(fds);
    struct stat hst;
    if (fd < 0 || fstat(fd, &hst) != 0
        || (size_t)hst.st_size < sizeof(HostShared)) return 0;
    void* r = mmap(0, HOST_RESERVE, PROT_NONE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (r == MAP_FAILED) return 0;
    if (mmap(r, hst.st_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED,
             fd, 0) == MAP_FAILED) { munmap(r, HOST_RESERVE); return 0; }
    g_hs_fd = fd;
    g_hs_mapped = hst.st_size;
    g_hs = (HostShared*)r;
    // a bound app is pid 2 inside: the host uses its own pid
    const char* hp = getenv("SILVER_HOST_PID");
    const char* sl = getenv("SILVER_APP_SLOT");
    int k = (sl && *sl) ? atoi(sl) : 0;
    if (hp && *hp && k > 0 && k < g_hs->slots) g_hs->app[k].app_pid = atoi(hp);
    return g_hs;
}

// the slots there are now: a part the block grew by is mapped first
static int hs_cap(void) {
    HostShared* h = host_shared();
    if (!h) return 0;
    int n = h->slots;
    size_t want = hs_bytes(n);
    if (want > g_hs_mapped) {
        if (mmap((char*)h + g_hs_mapped, want - g_hs_mapped,
                 PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, g_hs_fd,
                 (off_t)g_hs_mapped) == MAP_FAILED)
            return (int)((g_hs_mapped - sizeof(HostShared)) / sizeof(HostApp));
        g_hs_mapped = want;
    }
    return n;
}

// this process as the host sees it
static int host_self_pid(void) {
    const char* hp = getenv("SILVER_HOST_PID");
    return (hp && *hp) ? atoi(hp) : (int)getpid();
}

// the shared clipboard: written under an odd seq, read when even
static int shared_clip_put(int kind, const void* data, int n) {
    HostShared* h = host_shared();
    if (!h || n < 0 || n > HOST_CLIP) return 0;
    uint32_t s0 = __atomic_load_n(&h->clip_seq, __ATOMIC_ACQUIRE);
    __atomic_store_n(&h->clip_seq, s0 | 1, __ATOMIC_RELEASE);
    memcpy(h->clip, data, n);
    h->clip_kind = kind;
    h->clip_n    = n;
    __atomic_store_n(&h->clip_seq, (s0 | 1) + 1, __ATOMIC_RELEASE);
    return 1;
}

// its bytes when of that kind, malloc'd, else null
static char* shared_clip_get(int kind, int* n) {
    *n = 0;
    HostShared* h = host_shared();
    if (!h) return NULL;
    for (int tries = 0; tries < 100; tries++) {
        uint32_t s0 = __atomic_load_n(&h->clip_seq, __ATOMIC_ACQUIRE);
        if (s0 == 0) return NULL;
        if (s0 & 1) { usleep(100); continue; }
        int k = h->clip_kind, len = h->clip_n;
        if (k != kind || len < 0 || len > HOST_CLIP) return NULL;
        char* out = malloc(len + 1);
        memcpy(out, h->clip, len);
        out[len] = 0;
        if (__atomic_load_n(&h->clip_seq, __ATOMIC_ACQUIRE) == s0) {
            *n = len;
            return out;
        }
        free(out);
    }
    return NULL;
}

// this process's own slot (SILVER_APP_SLOT, 0 when unset — the primary app)
HOST_API int host_slot(void) {
    const char* s = getenv("SILVER_APP_SLOT");
    return (s && *s) ? atoi(s) : 0;
}

// post a message to a slot's ring (0 = to_ide, 1 = to_app). SPSC.
HOST_API void host_post2(int slot, int ring, int type, int a, int b, int c) {
    HostShared* h = host_shared();
    if (!h || slot < 0 || slot >= hs_cap()) return;
    HostRing* r = ring ? &h->app[slot].to_app : &h->app[slot].to_ide;
    uint32_t head = r->head;
    // The app consumes frame requests as a single flag.
    if (ring && type == HM_FRAME) {
        uint32_t count = head - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
        if (count >= HM_SLOTS ||
            (count && r->m[(head - 1) % HM_SLOTS].type == HM_FRAME))
            return;
    }
    // full: wait for the reader (a second at most), never overwrite
    for (int w = 0; head - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE)
                    >= HM_SLOTS && w < 10000; w++)
        usleep(100);
    if (head - __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE) >= HM_SLOTS)
        return;
    r->m[head % HM_SLOTS].type = type;
    r->m[head % HM_SLOTS].a = a;
    r->m[head % HM_SLOTS].b = b;
    r->m[head % HM_SLOTS].c = c;
    __sync_synchronize();
    r->head = head + 1;
}

// pop next message from a slot's ring; fills g_last, returns type (0 = empty).
static HostMsg g_last;
HOST_API int host_poll2(int slot, int ring) {
    HostShared* h = host_shared();
    if (!h || slot < 0 || slot >= hs_cap()) return 0;
    HostRing* r = ring ? &h->app[slot].to_app : &h->app[slot].to_ide;
    if (r->tail == r->head) { g_last.type = 0; return 0; }
    g_last = r->m[r->tail % HM_SLOTS];
    __sync_synchronize();
    r->tail = r->tail + 1;
    return g_last.type;
}
HOST_API int host_pa(void) { return g_last.a; }
HOST_API int host_pb(void) { return g_last.b; }
HOST_API int host_pc(void) { return g_last.c; }

// a slot's sound ring: the shared one under silver-host, a local one for a
// process run on its own (it records itself, nobody else reads it)
typedef struct { volatile int32_t* rate; volatile uint32_t* w; volatile uint32_t* r; int16_t* buf; } AudioAt;
static struct { volatile int32_t rate; volatile uint32_t w, r; int16_t buf[HOST_AUDIO * 2]; } g_local_audio;
static int audio_at(int slot, AudioAt* a) {
    HostShared* h = host_shared();
    if (h && slot >= 0 && slot < hs_cap()) {
        HostApp* ap = &h->app[slot];
        a->rate = &ap->audio_rate; a->w = &ap->audio_w; a->r = &ap->audio_r; a->buf = ap->audio;
        return 1;
    }
    if (slot != 0 && h) return 0;
    a->rate = &g_local_audio.rate; a->w = &g_local_audio.w; a->r = &g_local_audio.r; a->buf = g_local_audio.buf;
    return 1;
}

// the app side: every AudioOut write lands here as stereo frames at rate
HOST_API void host_audio_put(int slot, const int16_t* pcm, int frames, int rate, int channels) {
    AudioAt a;
    if (!pcm || frames <= 0 || channels <= 0 || !audio_at(slot, &a)) return;
    *a.rate = rate;
    uint32_t w = *a.w;
    for (int i = 0; i < frames; i++) {
        uint32_t k = (w % HOST_AUDIO) * 2;
        int16_t l = pcm[i * channels];
        int16_t r = (channels >= 2) ? pcm[i * channels + 1] : l;
        a.buf[k] = l; a.buf[k + 1] = r;
        w++;
    }
    __sync_synchronize();
    *a.w = w;
}

// the recording side: up to max stereo frames; a reader further behind than
// the ring holds resumes at the oldest frame still there
HOST_API int host_audio_take(int slot, int16_t* out, int max_frames) {
    AudioAt a;
    if (!out || max_frames <= 0 || !audio_at(slot, &a)) return 0;
    uint32_t w = *a.w, r = *a.r;
    if (w - r > HOST_AUDIO) r = w - HOST_AUDIO;
    int n = (int)(w - r);
    if (n > max_frames) n = max_frames;
    for (int i = 0; i < n; i++) {
        uint32_t k = (r % HOST_AUDIO) * 2;
        out[i * 2] = a.buf[k]; out[i * 2 + 1] = a.buf[k + 1];
        r++;
    }
    __sync_synchronize();
    *a.r = r;
    return n;
}
HOST_API int host_audio_rate(int slot) {
    AudioAt a;
    return audio_at(slot, &a) ? *a.rate : 0;
}

// a hosted slot whose sound orbiter plays from the ring
static HostApp* audio_played_at(int slot) {
    HostShared* h = host_shared();
    if (!h || slot <= 0 || slot >= hs_cap()) return 0;
    return h->app[slot].audio_play ? &h->app[slot] : 0;
}
HOST_API int host_audio_played(int slot) { return audio_played_at(slot) != 0; }

// the app side: wait while the player is more than lag frames behind
HOST_API void host_audio_pace(int slot, int lag) {
    HostApp* ap;
    while ((ap = audio_played_at(slot)) && ap->audio_w - ap->audio_p > (uint32_t)lag)
        usleep(1000);
}

// orbiter side: start (from the newest frame) or stop playing a slot
HOST_API void host_audio_play_set(int slot, int on) {
    HostShared* h = host_shared();
    if (!h || slot <= 0 || slot >= hs_cap()) return;
    HostApp* ap = &h->app[slot];
    ap->audio_p = ap->audio_w;
    __sync_synchronize();
    ap->audio_play = on;
}

// orbiter side: up to max stereo frames from the play index
HOST_API int host_audio_play_take(int slot, int16_t* out, int max_frames) {
    HostApp* ap = audio_played_at(slot);
    if (!ap || !out || max_frames <= 0) return 0;
    uint32_t w = ap->audio_w, p = ap->audio_p;
    if (w - p > HOST_AUDIO) p = w - HOST_AUDIO;
    int n = (int)(w - p);
    if (n > max_frames) n = max_frames;
    for (int i = 0; i < n; i++) {
        uint32_t k = (p % HOST_AUDIO) * 2;
        out[i * 2] = ap->audio[k]; out[i * 2 + 1] = ap->audio[k + 1];
        p++;
    }
    __sync_synchronize();
    ap->audio_p = p;
    return n;
}

#if defined(__linux__) && !defined(__ANDROID__)
#include <pthread.h>
// orbiter plays a slot's ring on plain alsa, on its own thread:
// a frozen app holds no stream, and its gap plays as silence
#define PLAYER_CHUNK 512
// the last SCOPE_N samples each slot played (mono, -1..1): the host's
// level and spectrum read them; written by the player, read anywhere
#define SCOPE_N 1024
typedef struct {
    int slot; volatile int stop; pthread_t tid;
    float scope[SCOPE_N]; int scope_at;
} SlotPlayer;
static void scope_put(SlotPlayer* sp, const int16_t* b, int n) {
    int at = sp->scope_at;
    for (int i = 0; i < n; i++) {
        sp->scope[at] = (b[i * 2] + b[i * 2 + 1]) * (0.5f / 32768.0f);
        at = (at + 1) % SCOPE_N;
    }
    sp->scope_at = at;
}
// one a slot, grown as slots are (orbiter's thread alone)
static SlotPlayer** g_players = 0;
static int          g_players_n = 0;
static SlotPlayer* player_of(int slot) {
    return (slot > 0 && slot < g_players_n) ? g_players[slot] : 0;
}
static void player_put(int slot, SlotPlayer* sp) {
    if (slot >= g_players_n) {
        int n = (slot + 1) * 2;
        g_players = realloc(g_players, n * sizeof(SlotPlayer*));
        memset(g_players + g_players_n, 0,
            (n - g_players_n) * sizeof(SlotPlayer*));
        g_players_n = n;
    }
    g_players[slot] = sp;
}

// two periods of the system's 1024 frame block: a shorter period
// moves every stream's block (a glitch), more would only add delay
static int player_params(snd_pcm_t* pcm, int rate) {
    snd_pcm_hw_params_t* hw;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_uframes_t per = 1024, buf = 2048;
    unsigned int rt = (unsigned int)rate;
    if (snd_pcm_hw_params_any(pcm, hw) < 0 ||
        snd_pcm_hw_params_set_access(pcm, hw,
            SND_PCM_ACCESS_RW_INTERLEAVED) < 0 ||
        snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE) < 0 ||
        snd_pcm_hw_params_set_channels(pcm, hw, 2) < 0 ||
        snd_pcm_hw_params_set_rate_near(pcm, hw, &rt, 0) < 0 ||
        snd_pcm_hw_params_set_period_size_near(pcm, hw, &per, 0) < 0 ||
        snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &buf) < 0 ||
        snd_pcm_hw_params(pcm, hw) < 0)
        return -1;
    return snd_pcm_prepare(pcm);
}

static void* slot_player_run(void* arg) {
    SlotPlayer* sp = arg;
    snd_pcm_t* pcm = 0;
    int rate = 0;
    int16_t buf[PLAYER_CHUNK * 2];
    while (!sp->stop) {
        int rt = host_audio_rate(sp->slot);
        if (rt != rate && rt > 0) {
            if (pcm) snd_pcm_close(pcm);
            pcm = 0;
            rate = rt;
            if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0 ||
                player_params(pcm, rt) < 0) {
                fprintf(stderr, "slot %d: no audio device\n", sp->slot);
                if (pcm) snd_pcm_close(pcm);
                pcm = 0;
            }
        }
        if (!pcm) {
            // no device: the ring still plays out in time, unheard, or
            // an app pacing on it (host_audio_pace) waits forever
            if (rate > 0) {
                host_audio_play_take(sp->slot, buf, PLAYER_CHUNK);
                usleep((useconds_t)(PLAYER_CHUNK * 1000000LL / rate));
            } else usleep(5000);
            continue;
        }
        // wait half a chunk for the app; then silence fills it
        int got = 0, waited = 0, half_ms = PLAYER_CHUNK * 500 / rate;
        while (!sp->stop && got < PLAYER_CHUNK) {
            got += host_audio_play_take(sp->slot, buf + got * 2, PLAYER_CHUNK - got);
            if (got >= PLAYER_CHUNK || waited >= half_ms) break;
            usleep(1000);
            waited++;
        }
        memset(buf + got * 2, 0, (size_t)(PLAYER_CHUNK - got) * 4);
        scope_put(sp, buf, PLAYER_CHUNK);
        snd_pcm_sframes_t wr = snd_pcm_writei(pcm, buf, PLAYER_CHUNK);
        if (wr < 0) snd_pcm_recover(pcm, (int)wr, 1);
    }
    if (pcm) { snd_pcm_drop(pcm); snd_pcm_close(pcm); }
    return 0;
}

HOST_API void host_audio_player_start(int slot) {
    if (slot <= 0 || slot >= hs_cap() || player_of(slot)) return;
    SlotPlayer* sp = calloc(1, sizeof(SlotPlayer));
    sp->slot = slot;
    host_audio_play_set(slot, 1);
    if (pthread_create(&sp->tid, 0, slot_player_run, sp) != 0) {
        host_audio_play_set(slot, 0);
        free(sp);
        return;
    }
    player_put(slot, sp);
}

HOST_API void host_audio_player_stop(int slot) {
    SlotPlayer* sp = player_of(slot);
    if (!sp) return;
    g_players[slot] = 0;
    host_audio_play_set(slot, 0);
    sp->stop = 1;
    pthread_join(sp->tid, 0);
    free(sp);
}

// the last n (at most SCOPE_N) samples slot played, oldest first;
// the count copied
HOST_API int host_audio_scope(int slot, float* out, int n) {
    SlotPlayer* sp = player_of(slot);
    if (!sp) return 0;
    if (n > SCOPE_N) n = SCOPE_N;
    int at = sp->scope_at;
    for (int i = 0; i < n; i++)
        out[i] = sp->scope[(at - n + i + SCOPE_N) % SCOPE_N];
    return n;
}

// the default mixer, opened once (through pulse or pipewire an open
// is a server round trip); each use reads what changed since
static snd_mixer_t* g_mixer;

static snd_mixer_t* mixer_open(void) {
    if (g_mixer) { snd_mixer_handle_events(g_mixer); return g_mixer; }
    snd_mixer_t* mx = 0;
    if (snd_mixer_open(&mx, 0) < 0) return 0;
    if (snd_mixer_attach(mx, "default") < 0 ||
        snd_mixer_selem_register(mx, 0, 0) < 0 ||
        snd_mixer_load(mx) < 0) {
        snd_mixer_close(mx); return 0;
    }
    g_mixer = mx;
    return mx;
}

// the machine's own volume: the default card's Master (else PCM)
// mixer control; through pulse or pipewire this is the output's level
static snd_mixer_elem_t* master_elem(snd_mixer_t** mx) {
    *mx = mixer_open();
    if (!*mx) return 0;
    const char* names[2] = { "Master", "PCM" };
    for (int i = 0; i < 2; i++) {
        snd_mixer_selem_id_t* id;
        snd_mixer_selem_id_alloca(&id);
        snd_mixer_selem_id_set_index(id, 0);
        snd_mixer_selem_id_set_name(id, names[i]);
        snd_mixer_elem_t* e = snd_mixer_find_selem(*mx, id);
        if (e && snd_mixer_selem_has_playback_volume(e)) return e;
    }
    return 0;
}

// the machine's volume 0..1 and its mute; 0 when there is no mixer
HOST_API int host_master_get(float* vol, int* muted) {
    snd_mixer_t* mx; snd_mixer_elem_t* e = master_elem(&mx);
    if (!e) return 0;
    long lo = 0, hi = 0, v = 0; int sw = 1;
    snd_mixer_selem_get_playback_volume_range(e, &lo, &hi);
    snd_mixer_selem_get_playback_volume(e, SND_MIXER_SCHN_FRONT_LEFT, &v);
    if (snd_mixer_selem_has_playback_switch(e))
        snd_mixer_selem_get_playback_switch(e, SND_MIXER_SCHN_FRONT_LEFT, &sw);
    *vol   = (hi > lo) ? (float)(v - lo) / (float)(hi - lo) : 0.0f;
    *muted = !sw;
    return 1;
}

HOST_API int host_master_set(float vol, int muted) {
    snd_mixer_t* mx; snd_mixer_elem_t* e = master_elem(&mx);
    if (!e) return 0;
    long lo = 0, hi = 0;
    snd_mixer_selem_get_playback_volume_range(e, &lo, &hi);
    if (vol < 0) vol = 0;
    if (vol > 1) vol = 1;
    snd_mixer_selem_set_playback_volume_all(e, lo + (long)(vol * (hi - lo) + 0.5f));
    if (snd_mixer_selem_has_playback_switch(e))
        snd_mixer_selem_set_playback_switch_all(e, !muted);
    return 1;
}
// the microphone's level 0..1 and its mute, as the master's
static snd_mixer_elem_t* capture_elem(snd_mixer_t** mx) {
    *mx = mixer_open();
    if (!*mx) return 0;
    const char* names[2] = { "Capture", "Mic" };
    for (int i = 0; i < 2; i++) {
        snd_mixer_selem_id_t* id;
        snd_mixer_selem_id_alloca(&id);
        snd_mixer_selem_id_set_index(id, 0);
        snd_mixer_selem_id_set_name(id, names[i]);
        snd_mixer_elem_t* e = snd_mixer_find_selem(*mx, id);
        if (e && snd_mixer_selem_has_capture_volume(e)) return e;
    }
    return 0;
}

HOST_API int host_capture_get(float* vol, int* muted) {
    snd_mixer_t* mx; snd_mixer_elem_t* e = capture_elem(&mx);
    if (!e) return 0;
    long lo = 0, hi = 0, v = 0; int sw = 1;
    snd_mixer_selem_get_capture_volume_range(e, &lo, &hi);
    snd_mixer_selem_get_capture_volume(e, SND_MIXER_SCHN_FRONT_LEFT, &v);
    if (snd_mixer_selem_has_capture_switch(e))
        snd_mixer_selem_get_capture_switch(e, SND_MIXER_SCHN_FRONT_LEFT, &sw);
    *vol   = (hi > lo) ? (float)(v - lo) / (float)(hi - lo) : 0.0f;
    *muted = !sw;
    return 1;
}

HOST_API int host_capture_set(float vol, int muted) {
    snd_mixer_t* mx; snd_mixer_elem_t* e = capture_elem(&mx);
    if (!e) return 0;
    long lo = 0, hi = 0;
    snd_mixer_selem_get_capture_volume_range(e, &lo, &hi);
    if (vol < 0) vol = 0;
    if (vol > 1) vol = 1;
    snd_mixer_selem_set_capture_volume_all(e, lo + (long)(vol * (hi - lo) + 0.5f));
    if (snd_mixer_selem_has_capture_switch(e))
        snd_mixer_selem_set_capture_switch_all(e, !muted);
    return 1;
}

// the screen's light: the first panel under /sys/class/backlight
static int backlight_dir(char* dir, size_t n) {
    DIR* d = opendir("/sys/class/backlight");
    if (!d) return 0;
    struct dirent* e; int got = 0;
    while (!got && (e = readdir(d)))
        if (e->d_name[0] != '.') {
            snprintf(dir, n, "/sys/class/backlight/%s", e->d_name);
            got = 1;
        }
    closedir(d);
    return got;
}

static long backlight_read(const char* dir, const char* name) {
    char f[400]; long v = -1;
    snprintf(f, sizeof f, "%s/%s", dir, name);
    FILE* fp = fopen(f, "r");
    if (fp) { if (fscanf(fp, "%ld", &v) != 1) v = -1; fclose(fp); }
    return v;
}

// the light 0..1; -1 with no panel to light
HOST_API float host_backlight_get(void) {
    char dir[300];
    if (!backlight_dir(dir, sizeof dir)) return -1;
    long hi = backlight_read(dir, "max_brightness");
    long v  = backlight_read(dir, "brightness");
    if (hi <= 0 || v < 0) return -1;
    return (float)v / (float)hi;
}

// never fully dark: 1 step of the panel's range at least
HOST_API int host_backlight_set(float level) {
    char dir[300], f[400];
    if (!backlight_dir(dir, sizeof dir)) return 0;
    long hi = backlight_read(dir, "max_brightness");
    if (hi <= 0) return 0;
    if (level < 0) level = 0;
    if (level > 1) level = 1;
    long v = (long)(level * hi + 0.5f);
    if (v < 1) v = 1;
    snprintf(f, sizeof f, "%s/brightness", dir);
    FILE* fp = fopen(f, "w");
    if (!fp) return 0;
    fprintf(fp, "%ld\n", v);
    fclose(fp);
    return 1;
}

// the first battery under /sys/class/power_supply: its charge 0..1
// and whether power comes in (charging or full); 0 with none
HOST_API int host_battery_get(float* level, int* charging) {
    DIR* d = opendir("/sys/class/power_supply");
    if (!d) return 0;
    struct dirent* e; int got = 0;
    while (!got && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char f[400], v[32] = {0};
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/type", e->d_name);
        FILE* fp = fopen(f, "r");
        if (!fp) continue;
        if (!fgets(v, sizeof v, fp)) v[0] = 0;
        fclose(fp);
        if (strncmp(v, "Battery", 7) != 0) continue;
        // a mouse's or a headset's battery is the device's, not ours
        snprintf(f, sizeof f, "/sys/class/power_supply/%s/scope", e->d_name);
        v[0] = 0;
        fp = fopen(f, "r");
        if (fp) { if (!fgets(v, sizeof v, fp)) v[0] = 0; fclose(fp); }
        if (strncmp(v, "Device", 6) == 0) continue;
        char dir[300];
        snprintf(dir, sizeof dir, "/sys/class/power_supply/%s", e->d_name);
        long c = backlight_read(dir, "capacity");
        if (c < 0) continue;
        *level = (float)c / 100.0f;
        snprintf(f, sizeof f, "%s/status", dir);
        v[0] = 0;
        fp = fopen(f, "r");
        if (fp) { if (!fgets(v, sizeof v, fp)) v[0] = 0; fclose(fp); }
        *charging = strncmp(v, "Charging", 8) == 0
                 || strncmp(v, "Full", 4) == 0;
        got = 1;
    }
    closedir(d);
    return got;
}
#else
// other platforms: the app keeps its own output
HOST_API int  host_battery_get(float* level, int* charging) { return 0; }
HOST_API float host_backlight_get(void) { return -1; }
HOST_API int  host_backlight_set(float level) { return 0; }
HOST_API int  host_master_get(float* vol, int* muted) { return 0; }
HOST_API int  host_master_set(float vol, int muted) { return 0; }
HOST_API int  host_capture_get(float* vol, int* muted) { return 0; }
HOST_API int  host_capture_set(float vol, int muted) { return 0; }
HOST_API void host_audio_player_start(int slot) { }
HOST_API void host_audio_player_stop(int slot)  { }
HOST_API int  host_audio_scope(int slot, float* out, int n) { return 0; }
#endif

// own-slot conveniences (the common case for an app or a summoned orbiter)
HOST_API void host_post(int ring, int type, int a, int b, int c) {
    host_post2(host_slot(), ring, type, a, b, c);
}
HOST_API int host_poll(int ring) { return host_poll2(host_slot(), ring); }

// one published surface of a slot, or null when the index is out of range
static SharedTex* host_tex_at(int slot, int side) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap())  return 0;
    if (side < 0 || side >= HOST_TEX)          return 0;
    return &hs->app[slot].tex[side];
}

// publish this process's shared surface (side 0 = app, 1 = ide, 2.. =
// instruments): both texture fds at once. the fds stay open here for the
// textures' whole life; consumers pull dups.
HOST_API void host_tex_publish(int slot, int side, int fd0, int fd1, int w, int h, int fmt) {
    HostShared* hs = host_shared();
    SharedTex*  t  = host_tex_at(slot, side);
    if (!hs || !t) return;
    // let any same-uid consumer pull our fds (yama scope 1 blocks otherwise)
#ifdef __linux__
    prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
#endif
    t->pid    = host_self_pid();
    t->fd0    = fd0;
    t->fd1    = fd1;
    t->front  = -1;              // nothing complete yet
    t->width  = w;
    t->height = h;
    t->format = fmt;
    t->used_w[0] = t->used_w[1] = w;
    t->used_h[0] = t->used_h[1] = h;
    __sync_synchronize();
    t->gen = t->gen + 1;
    if (!side) hs->app[slot].state = 2;
}

// retire a surface: gen 0 is how a consumer reads "this one is gone"
HOST_API void host_tex_clear(int slot, int side) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t) return;
    t->front = -1;
    t->fd0   = -1;
    t->fd1   = -1;
    __sync_synchronize();
    t->gen = 0;
}

HOST_API int host_tex_gen(int slot, int side) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t) return 0;
    return t->gen;
}

#ifdef __linux__
// The kernel checks the front again before sleeping.
HOST_API void host_wait_frames(int64_t mask, const int32_t *seen, int us) {
    mask &= ((1LL << 33) - 2);
    if (!mask || !seen || us <= 0) return;
    struct timespec delay = {0, us * 1000L};
    if (!(mask & (mask - 1))) {
        int slot = __builtin_ctzll(mask);
        SharedTex *t = host_tex_at(slot, 0);
        if (t && (syscall(SYS_futex, &t->front, FUTEX_WAIT,
                          seen[slot], &delay, NULL, 0) == 0 ||
                  errno == EAGAIN || errno == EINTR || errno == ETIMEDOUT))
            return;
    }
#if defined(SYS_futex_waitv) && defined(FUTEX_32) && __SIZEOF_LONG__ == 8
    else {
        struct futex_waitv items[32];
        int count = 0;
        for (int slot = 1; slot <= 32; ++slot) {
            if (!(mask & (1LL << slot))) continue;
            SharedTex *t = host_tex_at(slot, 0);
            if (!t) continue;
            items[count++] = (struct futex_waitv){
                .uaddr = (uintptr_t)&t->front,
                .val = (uint32_t)seen[slot], .flags = FUTEX_32
            };
        }
        struct timespec end;
        clock_gettime(CLOCK_MONOTONIC, &end);
        end.tv_nsec += delay.tv_nsec;
        if (end.tv_nsec >= 1000000000) {
            end.tv_nsec -= 1000000000;
            ++end.tv_sec;
        }
        if (count && (syscall(SYS_futex_waitv, items, count, 0, &end,
                              CLOCK_MONOTONIC) >= 0 ||
                      errno == EAGAIN || errno == EINTR || errno == ETIMEDOUT))
            return;
    }
#endif
    usleep(us);
}
#endif

// Publish the dimensions before the front changes.
static void host_commit(SharedTex *t, int slot, int side, int front) {
    __atomic_store_n(&t->front, front, __ATOMIC_RELEASE);
#ifdef __linux__
    if (slot > 0 && side == 0)
        syscall(SYS_futex, &t->front, FUTEX_WAKE, 1, NULL, NULL, 0);
#endif
}

// producer: this texture now holds a COMPLETE frame — show it
HOST_API void host_tex_flip(int slot, int side, int front) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t) return;
    host_commit(t, slot, side, front);
}

// producer: as host_tex_flip, the frame w x h at the texture's top left
HOST_API void host_tex_flip_used(int slot, int side, int front, int w,
                                 int h) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t || front < 0 || front > 1) return;
    t->used_w[front] = w;
    t->used_h[front] = h;
    host_commit(t, slot, side, front);
}

// consumer: the frame's size in texture which (0 or 1); 0 when unknown
HOST_API int host_tex_used(int slot, int side, int which, int* w, int* h) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t || which < 0 || which > 1) return 0;
    if (w) *w = t->used_w[which];
    if (h) *h = t->used_h[which];
    return 1;
}

// consumer: which of the two textures holds the newest complete frame
HOST_API int host_tex_front(int slot, int side) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t) return -1;
    return __atomic_load_n(&t->front, __ATOMIC_ACQUIRE);
}

// duplicate one published texture fd (which = 0/1) out of its owner.
// returns a LOCAL fd (caller owns it; vulkan import consumes it) or -1.
HOST_API int host_tex_pull(int slot, int side, int which, int* w, int* h, int* fmt) {
    SharedTex* t = host_tex_at(slot, side);
    if (!t) return -1;
    int fd = which ? t->fd1 : t->fd0;
    if (t->gen <= 0 || t->pid <= 0 || fd < 0) return -1;
    if (w)   *w   = t->width;
    if (h)   *h   = t->height;
    if (fmt) *fmt = t->format;
#ifdef __linux__
    // a dma-buf fd is only a number in the publisher: duplicate the real one
    if (t->pid == host_self_pid()) return dup(fd);
    int pfd = (int)syscall(SYS_pidfd_open, (pid_t)t->pid, 0);
    if (pfd < 0) return -1;
    int r = (int)syscall(SYS_pidfd_getfd, pfd, fd, 0);
    close(pfd);
    return r;
#else
    // an IOSurface id is global: it names the same surface in every process
    return fd;
#endif
}

// ask silver-host to build (if needed) + spawn a module into a free slot.
// returns the slot to watch, or -1 (no supervisor / table full).
HOST_API int host_app_request(const char* nm, int flags) {
    HostShared* hs = host_shared();
    if (!hs || !nm || !*nm || hs->host_pid <= 0) return -1;
    int n = hs_cap();
    // every slot taken: twice as many
    for (int k = 1; k < n; k++)
        if (hs->app[k].state == 0 || hs->app[k].state == 3) { n = 0; break; }
    if (n > 0) {
        size_t b = hs_bytes(n * 2);
        if (ftruncate(g_hs_fd, (off_t)b) == 0)
            hs->slots = (int32_t)((b - sizeof(HostShared)) / sizeof(HostApp));
    }
    int cap = hs_cap();
    for (int i = 1; i < cap; i++) {
        HostApp* ap = &hs->app[i];
        if (ap->state == 0 || ap->state == 3) {
            memset((void*)ap->tex, 0, sizeof(ap->tex));
            ap->to_ide.tail = ap->to_ide.head;
            ap->to_app.tail = ap->to_app.head;
            ap->app_pid = 0;
            ap->verdict = 0;
            ap->flags   = flags;
            strncpy((char*)ap->name, nm, sizeof(ap->name) - 1);
            ((char*)ap->name)[sizeof(ap->name) - 1] = 0;
            __sync_synchronize();
            ap->state = 1;
            kill((pid_t)hs->host_pid, SIGUSR1);
            return i;
        }
    }
    // a supervisor, every slot taken
    return -2;
}

HOST_API int host_app_state(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return 0;
    return hs->app[slot].state;
}

// the supervisor mounts it into the app's view (view_share): asked
// through the slot, waited for 3 s at most
HOST_API int host_app_share(int slot, const char* path, int rw) {
    HostShared* hs = host_shared();
    if (!hs || !path || !*path || slot <= 0 || slot >= hs_cap() ||
        hs->host_pid <= 0) return 0;
    HostApp* ap = &hs->app[slot];
    for (int w = 0; ap->share_state == 1 && w < 300; w++) usleep(10000);
    strncpy((char*)ap->share, path, sizeof(ap->share) - 1);
    ((char*)ap->share)[sizeof(ap->share) - 1] = 0;
    ap->share_rw = rw;
    __sync_synchronize();
    ap->share_state = 1;
    kill((pid_t)hs->host_pid, SIGUSR1);
    for (int w = 0; ap->share_state == 1 && w < 300; w++) usleep(10000);
    return ap->share_state == 2 ? 1 : 0;
}

HOST_API int host_app_pid(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return 0;
    return hs->app[slot].app_pid;
}

HOST_API int host_app_count(void) { return hs_cap(); }

HOST_API int host_app_flags(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return 0;
    return hs->app[slot].flags;
}

HOST_API int host_app_name(int slot, char* out, int cap) {
    HostShared* hs = host_shared();
    if (!hs || !out || cap < 2 || slot < 0 || slot >= hs_cap()) return 0;
    strncpy(out, (const char*)hs->app[slot].name, cap - 1);
    out[cap - 1] = 0;
    return (int)strlen(out);
}

// stop a hosted app; silver-host reaps it and marks the slot exited.
// NEVER slot 0: the peer OWNS the shared window — one window, many
// processes is the whole design. stopping the peer stops its WORLD, in
// place, while the process keeps compositing the shell.
// HM.close was just posted: the app closes itself (its sound stops
// cleanly). a SIGTERM only for one that has not, 300ms on; waited on
// a thread of its own, so the caller's frames go on meanwhile
struct app_stop { int slot; int pid; };
static void* app_stop_wait(void* p) {
    struct app_stop st = *(struct app_stop*)p;
    free(p);
    HostShared* hs = host_shared();
    for (int i = 0; i < 30; i++) {
        if ((hs && hs->app[st.slot].state == 3) || kill((pid_t)st.pid, 0) != 0)
            return NULL;
        usleep(10000);
    }
    if (kill((pid_t)st.pid, 0) == 0) kill((pid_t)st.pid, SIGTERM);
    return NULL;
}

HOST_API void host_app_stop(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot <= 0 || slot >= hs_cap()) return;
    int pid = hs->app[slot].app_pid;
    if (pid <= 0) return;
    struct app_stop* st = malloc(sizeof(*st));
    if (!st) return;
    st->slot = slot;
    st->pid  = pid;
    pthread_t t;
    if (pthread_create(&t, NULL, app_stop_wait, st) == 0) pthread_detach(t);
    else free(st);
}

// how the peer ended: 0 unset, >0 exit code+1, <0 -signal, -1000 build failed
HOST_API int host_app_verdict(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return 0;
    return hs->app[slot].verdict;
}

// freeze the peer process (debug-session stop) / thaw it again. slot 0 is
// allowed: the summoned shell pauses the very app it rides inside
HOST_API void host_app_pause(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return;
    int pid = hs->app[slot].app_pid;
    if (pid > 0) kill((pid_t)pid, SIGSTOP);
}
HOST_API void host_app_resume(int slot) {
    HostShared* hs = host_shared();
    if (!hs || slot < 0 || slot >= hs_cap()) return;
    int pid = hs->app[slot].app_pid;
    if (pid > 0) kill((pid_t)pid, SIGCONT);
}


// dictate (app->ide) and live-confirm (ide->app) are single latest-wins
// signals over the rings
HOST_API void host_dictate_set(int v) { host_post(0, HM_DICTATE, v, 0, 0); }
HOST_API void host_live_set(int v)    { host_post(1, HM_LIVE, v, 0, 0); }
#endif

// sound devices, each line "id|name"; the default by its id
#if defined(_WIN32)
#include <propsys.h>

// PKEY_Device_FriendlyName
static const PROPERTYKEY sound_name_key = {
    { 0xa45c254e, 0xdf1c, 0x4efd,
      { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

// the default is set through this undocumented interface
DEFINE_GUID(CLSID_PolicyConfigClient, 0x870af99c, 0x171d, 0x4f9e,
    0xaf,0x0d, 0xe6,0x3d,0xf4,0x0c,0x2b,0xc9);
DEFINE_GUID(IID_IPolicyConfig, 0xf8679f50, 0x850a, 0x41cf,
    0x9c,0x72, 0x43,0x0f,0x29,0x02,0x90,0xc8);

typedef struct PolicyConfig PolicyConfig;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PolicyConfig*, REFIID,
        void**);
    ULONG   (STDMETHODCALLTYPE *AddRef)(PolicyConfig*);
    ULONG   (STDMETHODCALLTYPE *Release)(PolicyConfig*);
    // GetMixFormat .. SetPropertyValue: unused, kept for the order
    void*   unused[10];
    HRESULT (STDMETHODCALLTYPE *SetDefaultEndpoint)(PolicyConfig*,
        LPCWSTR, ERole);
} PolicyConfigVtbl;
struct PolicyConfig { const PolicyConfigVtbl* lpVtbl; };

static IMMDeviceEnumerator* sound_enum(void) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = NULL;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL,
            CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&en)))
        return NULL;
    return en;
}

static int sound_utf8(LPCWSTR w, char* out, int cap) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL);
    if (n <= 0) out[0] = 0;
    return n;
}

HOST_API int host_sound_list(int inputs, char* out, int cap) {
    if (cap > 0) out[0] = 0;
    IMMDeviceEnumerator* en = sound_enum();
    if (!en) return 0;
    IMMDeviceCollection* all = NULL;
    int got = 0, len = 0;
    if (SUCCEEDED(en->lpVtbl->EnumAudioEndpoints(en,
            inputs ? eCapture : eRender, DEVICE_STATE_ACTIVE, &all))) {
        UINT n = 0;
        all->lpVtbl->GetCount(all, &n);
        for (UINT i = 0; i < n; i++) {
            IMMDevice* d = NULL;
            if (FAILED(all->lpVtbl->Item(all, i, &d))) continue;
            LPWSTR wid = NULL;
            char id[512] = "", name[256] = "";
            if (SUCCEEDED(d->lpVtbl->GetId(d, &wid))) {
                sound_utf8(wid, id, sizeof(id));
                CoTaskMemFree(wid);
            }
            IPropertyStore* ps = NULL;
            if (SUCCEEDED(d->lpVtbl->OpenPropertyStore(d, STGM_READ,
                    &ps))) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(ps->lpVtbl->GetValue(ps, &sound_name_key,
                        &v)) && v.vt == VT_LPWSTR)
                    sound_utf8(v.pwszVal, name, sizeof(name));
                PropVariantClear(&v);
                ps->lpVtbl->Release(ps);
            }
            d->lpVtbl->Release(d);
            int w = snprintf(out + len, cap - len, "%s|%s\n", id, name);
            if (w < 0 || len + w >= cap) break;
            len += w;
            got++;
        }
        all->lpVtbl->Release(all);
    }
    en->lpVtbl->Release(en);
    return got;
}

HOST_API int host_sound_default(int inputs, char* out, int cap) {
    if (cap > 0) out[0] = 0;
    IMMDeviceEnumerator* en = sound_enum();
    if (!en) return 0;
    IMMDevice* d = NULL;
    if (SUCCEEDED(en->lpVtbl->GetDefaultAudioEndpoint(en,
            inputs ? eCapture : eRender, eConsole, &d))) {
        LPWSTR wid = NULL;
        if (SUCCEEDED(d->lpVtbl->GetId(d, &wid))) {
            sound_utf8(wid, out, cap);
            CoTaskMemFree(wid);
        }
        d->lpVtbl->Release(d);
    }
    en->lpVtbl->Release(en);
    return (int)strlen(out);
}

HOST_API int host_sound_choose(int inputs, const char* id) {
    (void)inputs;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    WCHAR wid[512];
    if (MultiByteToWideChar(CP_UTF8, 0, id, -1, wid, 512) <= 0) return 0;
    PolicyConfig* pc = NULL;
    if (FAILED(CoCreateInstance(&CLSID_PolicyConfigClient, NULL,
            CLSCTX_ALL, &IID_IPolicyConfig, (void**)&pc)))
        return 0;
    // every role, as the system's own sound settings do
    int ok = SUCCEEDED(pc->lpVtbl->SetDefaultEndpoint(pc, wid, eConsole))
          && SUCCEEDED(pc->lpVtbl->SetDefaultEndpoint(pc, wid,
                eMultimedia))
          && SUCCEEDED(pc->lpVtbl->SetDefaultEndpoint(pc, wid,
                eCommunications));
    pc->lpVtbl->Release(pc);
    return ok;
}
#elif !defined(__APPLE__)
// elsewhere the app asks the sound server itself
HOST_API int host_sound_list(int inputs, char* out, int cap) {
    if (cap > 0) out[0] = 0;
    return 0;
}
HOST_API int host_sound_default(int inputs, char* out, int cap) {
    if (cap > 0) out[0] = 0;
    return 0;
}
HOST_API int host_sound_choose(int inputs, const char* id) {
    return 0;
}
#endif
