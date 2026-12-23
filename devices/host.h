#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// a dll exports nothing unnamed; devices owns these, others import
#ifndef AU_LINK_devices
#ifdef _WIN32
#define AU_LINK_devices __attribute__((dllimport))
#else
#define AU_LINK_devices
#endif
#endif
#define PLATFORM_API AU_LINK_devices

/* one window + input + gpu-surface layer for desktop and mobile.
   key codes, mods and actions keep GLFW's numbering so app code
   that stored key values keeps working. no vulkan here: the app
   asks for the native handle and creates its own surface. */

typedef struct platform_window platform_window;

#define PLATFORM_RELEASE          0
#define PLATFORM_PRESS            1
#define PLATFORM_REPEAT           2

#define PLATFORM_MOD_SHIFT        0x0001
#define PLATFORM_MOD_CONTROL      0x0002
#define PLATFORM_MOD_ALT          0x0004
#define PLATFORM_MOD_SUPER        0x0008

#define PLATFORM_MOUSE_LEFT       0
#define PLATFORM_MOUSE_RIGHT      1
#define PLATFORM_MOUSE_MIDDLE     2

#define PLATFORM_CURSOR_ARROW     0
#define PLATFORM_CURSOR_HRESIZE   1
#define PLATFORM_CURSOR_VRESIZE   2
#define PLATFORM_CURSOR_IBEAM     3
#define PLATFORM_CURSOR_HAND      4
// a corner: top left to bottom right
#define PLATFORM_CURSOR_DRESIZE   5
// a corner: bottom left to top right
#define PLATFORM_CURSOR_ARESIZE   6

#define PLATFORM_TOUCH_BEGIN      0
#define PLATFORM_TOUCH_MOVE       1
#define PLATFORM_TOUCH_END        2
#define PLATFORM_TOUCH_CANCEL     3

/* native handle kinds */
#define PLATFORM_NATIVE_METAL     1   /* a: CAMetalLayer*             */
#define PLATFORM_NATIVE_WIN32     2   /* a: HINSTANCE, b: HWND        */
#define PLATFORM_NATIVE_XCB       3   /* a: xcb_connection_t*, b: u32 */
#define PLATFORM_NATIVE_ANDROID   4   /* a: ANativeWindow*            */
#define PLATFORM_NATIVE_KMS       5   /* fd: drm master, window: connector id */

typedef struct platform_native {
    int   kind;
    void* a;
    void* b;
    uint32_t window;   /* xcb window id; kms: connector id */
    int   fd;          /* kms: drm master fd */
} platform_native;

/* GLFW key numbering */
#define PLATFORM_KEY_SPACE          32
#define PLATFORM_KEY_APOSTROPHE     39
#define PLATFORM_KEY_COMMA          44
#define PLATFORM_KEY_MINUS          45
#define PLATFORM_KEY_PERIOD         46
#define PLATFORM_KEY_SLASH          47
#define PLATFORM_KEY_0              48
#define PLATFORM_KEY_9              57
#define PLATFORM_KEY_SEMICOLON      59
#define PLATFORM_KEY_EQUAL          61
#define PLATFORM_KEY_A              65
#define PLATFORM_KEY_Z              90
#define PLATFORM_KEY_LEFT_BRACKET   91
#define PLATFORM_KEY_BACKSLASH      92
#define PLATFORM_KEY_RIGHT_BRACKET  93
#define PLATFORM_KEY_GRAVE_ACCENT   96
#define PLATFORM_KEY_ESCAPE         256
#define PLATFORM_KEY_ENTER          257
#define PLATFORM_KEY_TAB            258
#define PLATFORM_KEY_BACKSPACE      259
#define PLATFORM_KEY_INSERT         260
#define PLATFORM_KEY_DELETE         261
#define PLATFORM_KEY_RIGHT          262
#define PLATFORM_KEY_LEFT           263
#define PLATFORM_KEY_DOWN           264
#define PLATFORM_KEY_UP             265
#define PLATFORM_KEY_PAGE_UP        266
#define PLATFORM_KEY_PAGE_DOWN      267
#define PLATFORM_KEY_HOME           268
#define PLATFORM_KEY_END            269
#define PLATFORM_KEY_CAPS_LOCK      280
#define PLATFORM_KEY_SCROLL_LOCK    281
#define PLATFORM_KEY_NUM_LOCK       282
#define PLATFORM_KEY_PRINT_SCREEN   283
#define PLATFORM_KEY_PAUSE          284
#define PLATFORM_KEY_F1             290
#define PLATFORM_KEY_F12            301
#define PLATFORM_KEY_KP_0           320
#define PLATFORM_KEY_KP_9           329
#define PLATFORM_KEY_KP_DECIMAL     330
#define PLATFORM_KEY_KP_DIVIDE      331
#define PLATFORM_KEY_KP_MULTIPLY    332
#define PLATFORM_KEY_KP_SUBTRACT    333
#define PLATFORM_KEY_KP_ADD         334
#define PLATFORM_KEY_KP_ENTER       335
#define PLATFORM_KEY_KP_EQUAL       336
#define PLATFORM_KEY_LEFT_SHIFT     340
#define PLATFORM_KEY_LEFT_CONTROL   341
#define PLATFORM_KEY_LEFT_ALT       342
#define PLATFORM_KEY_LEFT_SUPER     343
#define PLATFORM_KEY_RIGHT_SHIFT    344
#define PLATFORM_KEY_RIGHT_CONTROL  345
#define PLATFORM_KEY_RIGHT_ALT      346
#define PLATFORM_KEY_RIGHT_SUPER    347
#define PLATFORM_KEY_MENU           348
// a phone's power button (no glfw number)
#define PLATFORM_KEY_POWER          349
// a phone's volume buttons
#define PLATFORM_KEY_VOLUME_DOWN    350
#define PLATFORM_KEY_VOLUME_UP      351
#define PLATFORM_KEY_LAST           351

typedef void (*platform_key_fn)      (platform_window* w, int key, int scancode, int action, int mods);
typedef void (*platform_char_fn)     (platform_window* w, uint32_t codepoint);
typedef void (*platform_mouse_fn)    (platform_window* w, int button, int action, int mods);
typedef void (*platform_cursor_fn)   (platform_window* w, double x, double y);
typedef void (*platform_enter_fn)    (platform_window* w, int entered);
typedef void (*platform_scroll_fn)   (platform_window* w, double dx, double dy);
typedef void (*platform_drop_fn)     (platform_window* w, int count, const char** paths);
typedef void (*platform_size_fn)     (platform_window* w, int width, int height);
typedef void (*platform_touch_fn)    (platform_window* w, int id, int phase, double x, double y);
typedef void (*platform_focus_fn)    (platform_window* w, int focused);
typedef bool (*platform_loop_fn)     (void* ctx);

/* lifecycle */
PLATFORM_API bool  platform_init      (void);
PLATFORM_API void  platform_terminate (void);
/* desktop: calls loop until it returns false. ios: never returns */
PLATFORM_API int   platform_run       (platform_loop_fn loop, void* ctx);
PLATFORM_API void  platform_poll      (void);
PLATFORM_API double platform_time     (void);

/* window */
PLATFORM_API platform_window* platform_window_create (int width, int height, const char* title, bool visible);
PLATFORM_API void  platform_window_destroy           (platform_window* w);
PLATFORM_API void  platform_window_show              (platform_window* w);
// brought to the front with the keyboard, over other windows
PLATFORM_API void  platform_window_raise             (platform_window* w);
PLATFORM_API void  platform_window_hide              (platform_window* w);
PLATFORM_API int   platform_window_refresh_hz        (platform_window* w);
/* the monitor the window is on: its place and size in pixels */
PLATFORM_API void  platform_screen_rect              (platform_window* w, int* x, int* y, int* width, int* height);
PLATFORM_API void  platform_window_presented         (platform_window* w, int pw, int ph);
PLATFORM_API bool  platform_window_should_close      (platform_window* w);
PLATFORM_API void  platform_window_set_title         (platform_window* w, const char* title);
PLATFORM_API void  platform_window_set_resizable     (platform_window* w, bool on);
PLATFORM_API void  platform_window_set_size          (platform_window* w, int width, int height);
PLATFORM_API void  platform_window_get_size          (platform_window* w, int* width, int* height);
PLATFORM_API void  platform_window_get_framebuffer   (platform_window* w, int* width, int* height);
PLATFORM_API void  platform_window_get_pos           (platform_window* w, int* x, int* y);
PLATFORM_API void  platform_window_set_pos           (platform_window* w, int x, int y);
PLATFORM_API float platform_window_scale             (platform_window* w);
PLATFORM_API void  platform_window_set_aspect        (platform_window* w, int num, int den);
PLATFORM_API void  platform_window_set_fullscreen    (platform_window* w, bool on);
PLATFORM_API bool  platform_window_fullscreen        (platform_window* w);
PLATFORM_API void  platform_window_safe_area         (platform_window* w, int* top, int* left, int* bottom, int* right);
PLATFORM_API void  platform_window_native            (platform_window* w, platform_native* out);
/* kms: scan out a dma-buf fd as the display framebuffer (no-op elsewhere) */
PLATFORM_API void  platform_window_present_dmabuf    (int fd, int width, int height, int stride, uint32_t fourcc);
PLATFORM_API int   platform_is_kms                   (void);  /* guest console: no window system */
PLATFORM_API int   platform_kms_scanout_buffer      (int* w, int* h, int* stride);
/* kms: scanout on drm card<minor> (vulkan's), page flips, cursor plane */
PLATFORM_API int   platform_kms_open                 (int minor);
// the panel's density (pixels a point), read only: no master taken
PLATFORM_API float platform_kms_density              (int minor);
PLATFORM_API int   platform_kms_add_fb               (int fd, int w, int h, int pitch);
PLATFORM_API void  platform_kms_clear_fbs            (void);
PLATFORM_API int   platform_kms_back                 (void);
PLATFORM_API void  platform_kms_wait                 (void);
PLATFORM_API void  platform_kms_flip                 (int slot);
// the panel lit or dark (the phone's screen; elsewhere nothing)
PLATFORM_API void  platform_screen_power             (int on);
// 1 while the panel is dark: nothing to draw for
PLATFORM_API int   platform_screen_dark              (void);
// the machine asleep until a wakeup source: 1 when it slept
PLATFORM_API int   platform_sleep                    (void);
// the battery's current (A, below 0 draining) and voltage: 1 read
PLATFORM_API int   platform_battery_draw             (float* amps, float* volts);
PLATFORM_API void  platform_kms_cursor_image         (const uint32_t* argb, int w, int h, int hx, int hy);
/* the pointer's easing: share of the way per display refresh */
PLATFORM_API void  platform_cursor_ease              (float amount);
PLATFORM_API void  platform_key_repeat               (int delay_ms, int rate);
PLATFORM_API int   platform_kms_mode_count           (void);
PLATFORM_API int   platform_kms_mode_info            (int i, int* w, int* h, int* hz);
PLATFORM_API int   platform_kms_mode_current         (void);
PLATFORM_API int   platform_kms_set_mode             (int i);
PLATFORM_API void  platform_window_set_user          (platform_window* w, void* user);
PLATFORM_API void* platform_window_get_user          (platform_window* w);

/* input */
PLATFORM_API int   platform_get_key          (platform_window* w, int key);
PLATFORM_API int   platform_get_mods         (platform_window* w);
PLATFORM_API void  platform_set_cursor       (platform_window* w, int kind);
/* mouse lock: hide the cursor while on (the kind comes back on release), warp it (client px) */
PLATFORM_API void  platform_cursor_lock      (platform_window* w, int on);
PLATFORM_API void  platform_warp_cursor      (platform_window* w, int x, int y);
PLATFORM_API void  platform_set_clipboard    (platform_window* w, const char* text);
PLATFORM_API const char* platform_get_clipboard (platform_window* w);
/* a picture on the clipboard, as png bytes */
PLATFORM_API void  platform_set_clipboard_png (platform_window* w, const uint8_t* data, int n);
PLATFORM_API const uint8_t* platform_get_clipboard_png (platform_window* w, int* n);
PLATFORM_API void  platform_show_keyboard    (platform_window* w, bool show);

/* joystick: polled. buttons/hats 0/1 per index, axes -1..1 */
PLATFORM_API bool  platform_joystick_present (int j);
#if defined(__linux__) && !defined(__ANDROID__)
PLATFORM_API bool  platform_joystick_gamepad (int j);
PLATFORM_API int   platform_joystick_control (int j, int button);
#endif
PLATFORM_API const uint8_t* platform_joystick_buttons (int j, int* count);
PLATFORM_API const float*   platform_joystick_axes    (int j, int* count);
PLATFORM_API const uint8_t* platform_joystick_hats    (int j, int* count);
// device motion: accelerometer (g) and gyro (rad/s), false where there is none
PLATFORM_API bool  platform_motion(float* accel, float* gyro);
// a pulse on the device's vibration motor: ms long, strength 0..1;
// 0 where there is none (a computer)
PLATFORM_API int   platform_haptic(int ms, float strength);
// interface orientation: 0 portrait, 1 landscape-left, 2 landscape-right.
// the accelerometer axes are DEVICE-relative, so a tilt-steered app must
// know which way round the interface is or its steering inverts
PLATFORM_API int   platform_orientation(void);
// a stable per-install id. ios gives identifierForVendor; android ANDROID_ID;
// macos the hardware uuid. empty where the platform has no notion of one
PLATFORM_API const char* platform_device_id(void);
/* peer-to-peer, the GKSession shape the old game used: send bytes to the peer,
   get bytes back. GKSession itself is gone from ios; MultipeerConnectivity is
   its successor and takes the same two calls. */
// advertise and browse under `service` (a bonjour type, <= 15 chars, a-z0-9-)
PLATFORM_API bool  platform_peer_start(const char* service);
PLATFORM_API void  platform_peer_stop(void);
// true once a peer is joined
PLATFORM_API bool  platform_peer_connected(void);
// the joined peer's display name, empty when unpaired
PLATFORM_API const char* platform_peer_name(void);
// reliable maps to MCSessionSendDataReliable, else unreliable
PLATFORM_API void  platform_peer_send(const void* data, int len, bool reliable);
// drain one queued packet into `out`; returns its length, 0 when empty.
// MCSession delivers off-thread, so packets are queued and polled here
PLATFORM_API int   platform_peer_poll(void* out, int max);

/* microphone: the input the system has selected for recording, mono s16 at the
   rate it runs (written to *rate). read returns the frames now available, 0 when
   none yet, negative once the device is gone */
PLATFORM_API bool  platform_mic_open (int* rate);
PLATFORM_API int   platform_mic_read (int16_t* out, int frames);
PLATFORM_API void  platform_mic_close(void);

/* callbacks */
PLATFORM_API void  platform_set_key_callback    (platform_window* w, platform_key_fn fn);
PLATFORM_API void  platform_set_char_callback   (platform_window* w, platform_char_fn fn);
PLATFORM_API void  platform_set_mouse_callback  (platform_window* w, platform_mouse_fn fn);
PLATFORM_API void  platform_set_cursor_callback (platform_window* w, platform_cursor_fn fn);
PLATFORM_API void  platform_set_enter_callback  (platform_window* w, platform_enter_fn fn);
PLATFORM_API void  platform_set_scroll_callback (platform_window* w, platform_scroll_fn fn);
PLATFORM_API void  platform_set_drop_callback   (platform_window* w, platform_drop_fn fn);
PLATFORM_API void  platform_set_size_callback   (platform_window* w, platform_size_fn fn);
PLATFORM_API void  platform_set_touch_callback  (platform_window* w, platform_touch_fn fn);
PLATFORM_API void  platform_set_focus_callback  (platform_window* w, platform_focus_fn fn);

/* the vulkan surface extension this platform needs, after VK_KHR_surface */
PLATFORM_API const char* platform_surface_extension (void);

/* android: NativeActivity's onCreate hands the activity here with the
   app's main, which runs on its own thread and ends with the activity */
PLATFORM_API void  platform_android_start (void* activity, int (*main)(int, char**));

#ifdef __cplusplus
}
#endif
#endif
