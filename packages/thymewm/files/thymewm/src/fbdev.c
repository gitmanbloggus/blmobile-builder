/*
 * Direct /dev/fb0 shell backend (scaffold).
 *
 * Rendering goes through LVGL's Linux fbdev driver (mmap + partial draw
 * buffer). Input is read directly from evdev with the same raw keycode rule
 * as the X11 WM (Linux evdev code + 8) and an explicit coordinate transform so
 * landscape rotation works without Xorg's SwapAxes/InvertY options.
 *
 * App launching currently stops at a clearly marked handoff boundary; the
 * shell itself is already runnable on a framebuffer for bring-up.
 */
#include "fbdev.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "keymap.h"
#include "log.h"
#include "lvgl.h"
#include "orient.h"
#include "xhandoff.h"
#include "media_overlay.h"

extern volatile sig_atomic_t g_thymewm_reload_apps;

#define FB_KEY_QUEUE 32
#define FB_HOME_HOLD_MS 450U
#define FB_BG_MAX 4

typedef struct {
    bool used;
    const thyme_app_t *app;
    thyme_xhandoff_t *xh;
    uint8_t *pixels;
    bool direct_pixels;
    lv_image_dsc_t dsc;
    int x, y, w, h;
    bool fullscreen;
    uint64_t last_used;
} fb_bg_task_t;

struct thyme_fbdev {
    const thyme_theme_t *theme;
    thyme_ui_t *ui;

    /* Effective config (paths copied so caller stacks may go away). */
    char fb_path[THYME_FBDEV_PATH_MAX];
    char touch_path[THYME_FBDEV_PATH_MAX];
    char keypad_path[THYME_FBDEV_PATH_MAX];
    int rotation_deg;
    bool auto_rotate;
    bool touch_swap_axes;
    bool touch_invert_x;
    bool touch_invert_y;
    bool claim_console;
    char xserver_cmd[512];
    char xdisplay[64];

    /* LVGL + direct framebuffer. */
    bool lv_ready;
    lv_display_t *disp;
    lv_indev_t *pointer;
    int width;              /* logical (rotated) shell size */
    int height;
    int panel_w;            /* physical framebuffer / pre-rotation size */
    int panel_h;

    /* Orientation sensor (auto rotate). */
    thyme_orient_t *orient;
    int desired_rotation;
    int orient_candidate;
    int orient_count;
    uint64_t orient_next_ms;
    thyme_fbdev_rotation_fn rotation_cb;
    void *rotation_ud;

    /* evdev input. */
    int touch_fd;
    int keypad_fd;
    int power_fd;
    int raw_min_x, raw_max_x;
    int raw_min_y, raw_max_y;
    int raw_x, raw_y;
    bool ptr_pressed;
    bool relative_ptr;      /* evdev device is a mouse (REL axes), not touch */
    bool relative_init;
    lv_obj_t *cursor;       /* shell pointer for relative devices */
    int phys_x, phys_y;     /* physical panel coordinates (for LVGL) */
    int ptr_x, ptr_y;       /* logical shell coordinates */

    struct {
        uint16_t code;
        bool down;
    } keyq[FB_KEY_QUEUE];
    int keyq_head;
    int keyq_tail;
    bool key_capture_active;
    int key_capture_action;

    /* Physical buttons + Settings. */
    thyme_keymap_t keymap;
    bool virtual_nav;
    bool home_key_down;
    bool home_key_triggered;
    uint64_t home_key_deadline_ms;
    uint16_t home_keycode;

    /* Deferred theme switch requested by the carousel. */
    bool theme_switch_pending;
    char pending_theme_dir[THYME_THEME_PATH_MAX];
    thyme_fbdev_theme_switch_fn theme_switch_cb;
    void *theme_switch_ud;
    thyme_fbdev_apps_reload_fn apps_reload_cb;
    void *apps_reload_ud;

    /* Deferred Xorg app handoff. */
    const thyme_app_t *pending_app;
    bool handoff_pending;
    /* Recent-task history for the shell task manager (single handoff app). */
    const thyme_app_t *recent_apps[THYME_TASK_MAX];
    int recent_count;
    bool recents_open;
    thyme_fbdev_handoff_fn handoff_cb;
    void *handoff_ud;
    thyme_xhandoff_t *xh;
    const thyme_app_t *app_current;
    fb_bg_task_t bg[FB_BG_MAX];
    uint64_t bg_clock;

    /* LVGL image composited above the shell (below/over bars by geometry). */
    lv_obj_t *app_img;
    lv_image_dsc_t app_dsc;
    uint8_t *app_pixels;
    bool app_pixels_direct;
    int app_x, app_y, app_w, app_h;
    bool app_active;
    bool app_fullscreen;
    bool app_touch_inside;
    bool ui_touch_inside;
    bool tap_down;
    uint64_t last_tap_ms;
    int last_tap_x, last_tap_y;
    uint64_t chrome_overlay_until_ms;
    bool chrome_overlay_visible;

    /* Fullscreen shared-memory media overlay (external mediaplayer). */
    thyme_media_overlay_t *overlay;
    lv_obj_t *overlay_img;
    lv_image_dsc_t overlay_dsc;
    bool overlay_active;
    uint32_t overlay_last_frame;
    uint64_t overlay_next_scan_ms;

    /* Console takeover / blank prevention. */
    bool console_done;
    int console_fd;
    int blank_fd;
    bool blank_failed;

    bool running;
};

static volatile sig_atomic_t g_fb_stop_requested;

static void on_fb_signal(int sig)
{
    (void)sig;
    g_fb_stop_requested = 1;
}

void thyme_fbdev_config_defaults(thyme_fbdev_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->fb_path = "/dev/fb0";
    cfg->touch_path = "/dev/input/event1";
    cfg->keypad_path = "/dev/input/event0";
    cfg->rotation_deg = 0;
    cfg->claim_console = true;
    cfg->xserver_cmd = NULL;
    cfg->xdisplay = ":1";
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void copy_path(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static int open_evdev(const char *path)
{
    if (!path || !path[0]) return -1;
    return open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

static bool is_motus_power_key(int fd)
{
    char name[64] = {0};
    return fd >= 0 && ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0 &&
           strcmp(name, "motus-power-key") == 0;
}

static int open_motus_power_key(int touch_fd, int keypad_fd)
{
    /* The Backflip gets its power key from the modem, on a separate evdev. */
    if (is_motus_power_key(touch_fd) || is_motus_power_key(keypad_fd)) return -1;
    DIR *dir = opendir("/dev/input");
    if (!dir) return -1;

    int fd = -1;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[sizeof("/dev/input/") + NAME_MAX];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        fd = open_evdev(path);
        if (is_motus_power_key(fd)) break;
        if (fd >= 0) close(fd);
        fd = -1;
    }
    closedir(dir);
    return fd;
}

static void query_abs_range(int fd, int code, int *min, int *max,
                            int fallback_min, int fallback_max)
{
    *min = fallback_min;
    *max = fallback_max;
    if (fd < 0) return;
    struct input_absinfo info;
    memset(&info, 0, sizeof(info));
    if (ioctl(fd, EVIOCGABS(code), &info) == 0 && info.maximum > info.minimum) {
        *min = info.minimum;
        *max = info.maximum;
    }
}

static void fb_queue_key(thyme_fbdev_t *fb, uint16_t code, bool down)
{
    int next = (fb->keyq_tail + 1) % FB_KEY_QUEUE;
    if (next == fb->keyq_head) return;
    fb->keyq[fb->keyq_tail].code = code;
    fb->keyq[fb->keyq_tail].down = down;
    fb->keyq_tail = next;
}

static bool fb_pop_key(thyme_fbdev_t *fb, uint16_t *code, bool *down)
{
    if (fb->keyq_head == fb->keyq_tail) return false;
    *code = fb->keyq[fb->keyq_head].code;
    if (down) *down = fb->keyq[fb->keyq_head].down;
    fb->keyq_head = (fb->keyq_head + 1) % FB_KEY_QUEUE;
    return true;
}

static void fb_update_pointer(thyme_fbdev_t *fb)
{
    if (!fb) return;
    if (fb->relative_ptr) {
        /* Mouse: raw_x/raw_y are already logical shell coordinates. */
        int lx = fb->raw_x, ly = fb->raw_y;
        if (lx < 0) lx = 0;
        if (ly < 0) ly = 0;
        if (lx >= fb->width) lx = fb->width - 1;
        if (ly >= fb->height) ly = fb->height - 1;
        fb->raw_x = lx;
        fb->raw_y = ly;
        fb->phys_x = lx;
        fb->phys_y = ly;
        if (fb->cursor) {
            lv_obj_set_pos(fb->cursor, lx - lv_obj_get_width(fb->cursor) / 2,
                           ly - lv_obj_get_height(fb->cursor) / 2);
        }
        return;
    }
    int px = 0, py = 0;
    thyme_fbdev_map_touch(fb->panel_w, fb->panel_h,
                          fb->raw_min_x, fb->raw_max_x,
                          fb->raw_min_y, fb->raw_max_y,
                          fb->touch_swap_axes, fb->touch_invert_x,
                          fb->touch_invert_y, fb->raw_x, fb->raw_y,
                          &px, &py);
    fb->phys_x = px;
    fb->phys_y = py;
    /* Map physical panel coordinates to the logical rotated shell (same
     * transform LVGL applies to pointer events). */
    int lx = px, ly = py;
    switch (fb->rotation_deg) {
    case 90:
        lx = fb->panel_h - py - 1;
        ly = px;
        break;
    case 180:
        lx = fb->panel_w - px - 1;
        ly = fb->panel_h - py - 1;
        break;
    case 270:
        lx = py;
        ly = fb->panel_w - px - 1;
        break;
    default:
        break;
    }
    if (lx < 0) lx = 0;
    if (ly < 0) ly = 0;
    if (lx >= fb->width) lx = fb->width - 1;
    if (ly >= fb->height) ly = fb->height - 1;
    fb->ptr_x = lx;
    fb->ptr_y = ly;
}

static void fb_make_cursor(thyme_fbdev_t *fb)
{
    if (fb->cursor || !fb->lv_ready) return;
    lv_obj_t *cur = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(cur);
    lv_obj_set_size(cur, 14, 14);
    lv_obj_set_style_radius(cur, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(cur, 2, 0);
    thyme_color_t ac = fb->theme ? fb->theme->palette.accent : (thyme_color_t){0x33, 0xb5, 0xe5};
    lv_obj_set_style_border_color(cur, lv_color_hex(((uint32_t)ac.r << 16) | ((uint32_t)ac.g << 8) | ac.b), 0);
    lv_obj_set_style_border_opa(cur, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(cur, LV_OPA_TRANSP, 0);
    lv_obj_set_clickable(cur, false);
    lv_obj_set_scrollable(cur, false);
    fb->cursor = cur;
}

static void fb_read_fd(thyme_fbdev_t *fb, int fd, bool is_touch)
{
    if (fd < 0) return;
    struct input_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_ABS) {
            if (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X) {
                fb->raw_x = ev.value;
            } else if (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y) {
                fb->raw_y = ev.value;
            } else if (ev.code == ABS_MT_TRACKING_ID) {
                fb->ptr_pressed = ev.value >= 0;
            }
        } else if (ev.type == EV_REL) {
            /* Relative device (PS/2 mouse in the qemu VM): treat the raw
             * fields as logical shell coordinates instead of touch axes. */
            if (!fb->relative_ptr) {
                fb->relative_ptr = true;
                if (!fb->relative_init) {
                    fb->raw_x = fb->width / 2;
                    fb->raw_y = fb->height / 2;
                    fb->relative_init = true;
                }
                fb_make_cursor(fb);
            }
            if (ev.code == REL_X) fb->raw_x += ev.value;
            else if (ev.code == REL_Y) fb->raw_y += ev.value;
        } else if (ev.type == EV_KEY) {
            if (is_touch && (ev.code == BTN_TOUCH || ev.code == BTN_LEFT)) {
                fb->ptr_pressed = ev.value != 0;
            } else if (ev.value == 0 || ev.value == 1) {
                /* Preserve press/release state: Xorg apps need held
                 * Shift/Alt modifiers for characters and shortcuts, while
                 * the shell button map only reacts to presses. */
                fb_queue_key(fb, ev.code, ev.value != 0);
            }
        }
    }
    if (is_touch) fb_update_pointer(fb);
}

static void fb_input_poll(thyme_fbdev_t *fb)
{
    fb_read_fd(fb, fb->touch_fd, true);
    fb_read_fd(fb, fb->keypad_fd, false);
    fb_read_fd(fb, fb->power_fd, false);
}

static void fb_pointer_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    thyme_fbdev_t *fb = lv_indev_get_user_data(indev);
    if (!fb) return;
    data->point.x = fb->phys_x;
    data->point.y = fb->phys_y;
    if (fb->app_active && !fb->ui_touch_inside) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    data->state = fb->ptr_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void fb_finish_key_capture(thyme_fbdev_t *fb, uint16_t linux_code,
                                  bool cancel)
{
    int action = fb->key_capture_action;
    fb->key_capture_active = false;
    fb->key_capture_action = -1;
    if (action < 0 || action >= THYME_ACTION_COUNT) return;
    if (cancel) {
        if (fb->ui) thyme_ui_key_capture_result(fb->ui, action, NULL, false);
        return;
    }
    KeyCode xcode = (KeyCode)(linux_code + 8U);
    if (!thyme_keymap_assign(&fb->keymap, action, xcode)) {
        if (fb->ui) thyme_ui_key_capture_result(fb->ui, action, NULL, false);
        return;
    }
    char err[160];
    if (!thyme_keymap_save(&fb->keymap, err, sizeof(err))) {
        THYME_LOG_WARN("button map: %s", err);
    }
    char label[96];
    thyme_keymap_format_key(xcode, label, sizeof(label));
    if (fb->ui) thyme_ui_key_capture_result(fb->ui, action, label, true);
}

static void fb_tick_home_hold(thyme_fbdev_t *fb)
{
    if (!fb || !fb->home_key_down || fb->home_key_triggered) return;
    if (monotonic_ms() >= fb->home_key_deadline_ms) {
        fb->home_key_triggered = true;
        thyme_fbdev_toggle_recents(fb);
    }
}

static void fb_process_keys(thyme_fbdev_t *fb)
{
    uint16_t code;
    bool down;
    while (fb_pop_key(fb, &code, &down)) {
        if (fb->key_capture_active) {
            if (!down) continue;
            fb_finish_key_capture(fb, code, code == KEY_ESC);
            continue;
        }
        int action = thyme_keymap_action_for(&fb->keymap, (KeyCode)(code + 8U));
        if (!down) {
            if (action == THYME_ACTION_HOME) {
                if (fb->home_key_down && code == fb->home_keycode)
                    fb->home_key_down = false;
                continue;
            }
            /* Forward releases of unmapped keys to a focused Xorg app so it
             * sees the full press/release pair (especially modifiers). */
            if (action < 0 && fb->app_active && fb->overlay_active && fb->overlay) {
                thyme_media_overlay_key(fb->overlay, (int)code, false);
            } else if (action < 0 && fb->app_active && fb->xh) {
                thyme_xhandoff_key(fb->xh, (int)code, false);
            }
            continue;
        }
        if (action == THYME_ACTION_HOME) {
            if (fb->home_key_down) continue; /* auto-repeat while held */
            fb->home_key_down = true;
            fb->home_key_triggered = false;
            fb->home_keycode = code;
            fb->home_key_deadline_ms = monotonic_ms() + FB_HOME_HOLD_MS;
            /* Short press goes home immediately; holding past the deadline
             * opens the task manager (recents). */
            thyme_fbdev_show_home(fb);
            continue;
        }
        if (action == THYME_ACTION_BACK) {
            thyme_fbdev_back(fb);
            continue;
        }
        if (action == THYME_ACTION_MENU) {
            thyme_fbdev_app_menu(fb);
            continue;
        }
        if (action == THYME_ACTION_VOLUME_UP) {
            if (fb->ui) thyme_ui_volume_step(fb->ui, 5);
            continue;
        }
        if (action == THYME_ACTION_VOLUME_DOWN) {
            if (fb->ui) thyme_ui_volume_step(fb->ui, -5);
            continue;
        }
        if (action == THYME_ACTION_MUTE) {
            if (fb->ui) thyme_ui_toggle_mute(fb->ui);
            continue;
        }
        if (action == THYME_ACTION_POWER) {
            if (fb->ui) thyme_ui_power_key(fb->ui);
            continue;
        }
        if (fb->app_active && fb->overlay_active && fb->overlay) {
            thyme_media_overlay_key(fb->overlay, (int)code, true);
            continue;
        }
        if (fb->app_active && fb->xh) {
            thyme_xhandoff_key(fb->xh, (int)code, true);
            continue;
        }
        if (!fb->ui) continue;
        switch (code) {
        case KEY_ESC:
            thyme_ui_handle_key(fb->ui, THYME_UI_KEY_ESCAPE, NULL);
            break;
        case KEY_BACKSPACE:
            thyme_ui_handle_key(fb->ui, THYME_UI_KEY_BACKSPACE, NULL);
            break;
        case KEY_ENTER:
        case KEY_KPENTER:
            thyme_ui_handle_key(fb->ui, THYME_UI_KEY_ENTER, NULL);
            break;
        case KEY_LEFT:
            thyme_ui_handle_key(fb->ui, THYME_UI_KEY_LEFT, NULL);
            break;
        case KEY_RIGHT:
            thyme_ui_handle_key(fb->ui, THYME_UI_KEY_RIGHT, NULL);
            break;
        default:
            break;
        }
    }
}

static void fb_app_geometry(const thyme_fbdev_t *fb, bool fullscreen,
                            int *x, int *y, int *w, int *h)
{
    const thyme_theme_t *t = fb->theme;
    if (fullscreen) {
        *x = 0;
        *y = 0;
        *w = fb->width;
        *h = fb->height;
        return;
    }
    int top = t->status.visible ? t->status.height : 0;
    int nav = (fb->virtual_nav && t->nav_bar.visible) ? t->nav_bar.height : 0;
    /* Status-bar apps use the full area below the status bar, including the
     * dock strip (the dock is covered while an app is active). Only the
     * optional virtual navigation bar, if enabled, keeps its own strip. */
    int margin = t->window_margin;
    int ax = margin;
    int ay = top + margin;
    int aw = fb->width - 2 * margin;
    int ah = fb->height - top - nav - 2 * margin;
    if (aw < 1) aw = 1;
    if (ah < 1) ah = 1;
    *x = ax;
    *y = ay;
    *w = aw;
    *h = ah;
}

static void fb_recent_push(thyme_fbdev_t *fb, const thyme_app_t *app);

static bool fb_app_attach_image(thyme_fbdev_t *fb)
{
    if (!fb) return false;
    lv_obj_t *img = lv_image_create(lv_screen_active());
    if (!img) return false;
    fb->app_img = img;
    lv_image_set_src(img, &fb->app_dsc);
    lv_obj_set_pos(img, fb->app_x, fb->app_y);
    lv_obj_set_size(img, fb->app_w, fb->app_h);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_clickable(img, false);
    lv_obj_set_scrollable(img, false);
    lv_obj_move_foreground(img);
    return true;
}

static void fb_app_keyboard_sync(thyme_fbdev_t *fb)
{
    if (!fb || !fb->ui) return;
    bool wanted = false;
    if (fb->overlay_active) {
        wanted = false;
    } else if (fb->xh && thyme_xhandoff_keyboard_wanted(fb->xh, &wanted)) {
        /* wanted filled */
    } else {
        wanted = false;
    }
    thyme_ui_app_keyboard(fb->ui, wanted);
}

static void fb_overlay_ui_close(thyme_fbdev_t *fb, bool restore_ui)
{
    if (!fb) return;
    bool was = fb->overlay_active;
    if (fb->overlay_img) {
        lv_obj_delete(fb->overlay_img);
        fb->overlay_img = NULL;
    }
    memset(&fb->overlay_dsc, 0, sizeof(fb->overlay_dsc));
    if (fb->overlay && thyme_media_overlay_active(fb->overlay))
        thyme_media_overlay_close(fb->overlay);
    fb->overlay_active = false;
    fb->overlay_last_frame = 0;
    if (!was) return;
    fb->chrome_overlay_until_ms = 0;
    fb->chrome_overlay_visible = false;
    if (restore_ui && fb->ui) {
        if (fb->app_active && fb->app_current) {
            thyme_ui_set_active_fullscreen(fb->ui, fb->app_current->name,
                                           fb->app_fullscreen);
            fb_app_keyboard_sync(fb);
        } else {
            thyme_ui_set_active(fb->ui, NULL);
        }
        lv_obj_t *scr = lv_screen_active();
        if (scr) lv_obj_invalidate(scr);
    }
}

static void fb_overlay_begin(thyme_fbdev_t *fb)
{
    if (!fb || !fb->overlay || !thyme_media_overlay_active(fb->overlay)) return;
    int w = thyme_media_overlay_width(fb->overlay);
    int h = thyme_media_overlay_height(fb->overlay);
    uint8_t *pixels = thyme_media_overlay_pixels(fb->overlay);
    if (w <= 0 || h <= 0 || !pixels) {
        thyme_media_overlay_close(fb->overlay);
        return;
    }
    memset(&fb->overlay_dsc, 0, sizeof(fb->overlay_dsc));
    fb->overlay_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    fb->overlay_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    fb->overlay_dsc.header.w = (uint32_t)w;
    fb->overlay_dsc.header.h = (uint32_t)h;
    fb->overlay_dsc.header.stride = (uint32_t)(w * 2);
    fb->overlay_dsc.data_size = (uint32_t)((size_t)w * (size_t)h * 2U);
    fb->overlay_dsc.data = pixels;
    lv_obj_t *img = lv_image_create(lv_screen_active());
    if (!img) {
        thyme_media_overlay_close(fb->overlay);
        return;
    }
    fb->overlay_img = img;
    lv_image_set_src(img, &fb->overlay_dsc);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_set_size(img, fb->width, fb->height);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_clickable(img, false);
    lv_obj_set_scrollable(img, false);
    lv_obj_move_foreground(img);
    fb->overlay_active = true;
    fb->overlay_last_frame = thyme_media_overlay_frame_seq(fb->overlay);
    fb->chrome_overlay_until_ms = 0;
    fb->chrome_overlay_visible = false;
    fb->app_touch_inside = false;
    fb->ui_touch_inside = false;
    fb->tap_down = false;
    if (fb->ui) {
        thyme_ui_set_active_fullscreen(fb->ui, "MediaPlayer", true);
        fb_app_keyboard_sync(fb);
    }
    THYME_LOG_INFO("fbdev: media overlay active %dx%d", w, h);
}

static void fb_overlay_poll(thyme_fbdev_t *fb, uint64_t now)
{
    if (!fb || !fb->overlay) return;
    if (!fb->overlay_active) {
        if (!fb->app_active || !fb->app_current || !fb->app_current->android_app ||
            !fb->xh)
            return;
        if (now < fb->overlay_next_scan_ms) return;
        fb->overlay_next_scan_ms = now + 120U;
        if (thyme_media_overlay_try_open(fb->overlay))
            fb_overlay_begin(fb);
        return;
    }
    if (!thyme_media_overlay_alive(fb->overlay)) {
        THYME_LOG_INFO("fbdev: media overlay ended");
        fb_overlay_ui_close(fb, true);
        return;
    }
    uint32_t seq = thyme_media_overlay_frame_seq(fb->overlay);
    if (seq != fb->overlay_last_frame) {
        fb->overlay_last_frame = seq;
        if (fb->overlay_img) lv_obj_invalidate(fb->overlay_img);
    }
}

static void fb_app_end(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb_overlay_ui_close(fb, false);
    if (fb->app_img) {
        lv_obj_delete(fb->app_img);
        fb->app_img = NULL;
    }
    if (!fb->app_pixels_direct) free(fb->app_pixels);
    fb->app_pixels = NULL;
    fb->app_pixels_direct = false;
    memset(&fb->app_dsc, 0, sizeof(fb->app_dsc));
    fb->app_current = NULL;
    fb->app_active = false;
    fb->app_fullscreen = false;
    fb->app_touch_inside = false;
    fb->ui_touch_inside = false;
    fb->tap_down = false;
    fb->last_tap_ms = 0;
    fb->chrome_overlay_until_ms = 0;
    fb->chrome_overlay_visible = false;
    fb->app_w = fb->app_h = 0;
    if (fb->ui) {
        thyme_ui_hide_app_placeholder(fb->ui);
        thyme_ui_set_active(fb->ui, NULL);
    }
    lv_obj_t *scr = lv_screen_active();
    if (scr) lv_obj_invalidate(scr);
}

static void fb_end_handoff(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb_overlay_ui_close(fb, false);
    if (fb->xh) {
        thyme_xhandoff_destroy(fb->xh);
        fb->xh = NULL;
    }
    if (fb->app_active) fb_app_end(fb);
    fb->app_current = NULL;
    fb->pending_app = NULL;
    fb->handoff_pending = false;
}

static void fb_bg_clear_app(fb_bg_task_t *t)
{
    if (!t) return;
    if (t->xh) {
        thyme_xhandoff_destroy(t->xh);
        t->xh = NULL;
    }
    if (!t->direct_pixels) free(t->pixels);
    memset(t, 0, sizeof(*t));
}

static void fb_bg_remove(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app) return;
    for (int i = 0; i < FB_BG_MAX; i++) {
        fb_bg_task_t *t = &fb->bg[i];
        if (!t->used || !t->app) continue;
        if (t->app == app || strcmp(t->app->id, app->id) == 0)
            fb_bg_clear_app(t);
    }
}

static int fb_bg_find_id(const thyme_fbdev_t *fb, const char *id)
{
    if (!fb || !id) return -1;
    for (int i = 0; i < FB_BG_MAX; i++) {
        if (fb->bg[i].used && fb->bg[i].app &&
            strcmp(fb->bg[i].app->id, id) == 0)
            return i;
    }
    return -1;
}

static bool fb_bg_any(const thyme_fbdev_t *fb)
{
    if (!fb) return false;
    for (int i = 0; i < FB_BG_MAX; i++) {
        if (fb->bg[i].used) return true;
    }
    return false;
}

/* Hide the current app surface without killing its X server/process. */
static void fb_bg_push_active(thyme_fbdev_t *fb)
{
    if (!fb || !fb->xh || !fb->app_current || !fb->app_pixels || !fb->app_img)
        return;
    int slot = -1;
    for (int i = 0; i < FB_BG_MAX; i++) {
        if (!fb->bg[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < FB_BG_MAX; i++) {
            if (fb->bg[i].last_used < oldest) {
                oldest = fb->bg[i].last_used;
                slot = i;
            }
        }
        if (slot >= 0) fb_bg_clear_app(&fb->bg[slot]);
    }
    if (slot < 0) return;
    fb_bg_task_t *t = &fb->bg[slot];
    t->used = true;
    t->app = fb->app_current;
    t->xh = fb->xh;
    t->pixels = fb->app_pixels;
    t->direct_pixels = fb->app_pixels_direct;
    t->dsc = fb->app_dsc;
    t->x = fb->app_x;
    t->y = fb->app_y;
    t->w = fb->app_w;
    t->h = fb->app_h;
    t->fullscreen = fb->app_fullscreen;
    t->last_used = ++fb->bg_clock;

    lv_obj_delete(fb->app_img);
    fb->app_img = NULL;
    fb->app_pixels = NULL;
    fb->app_pixels_direct = false;
    fb->xh = NULL;
    fb->app_current = NULL;
    memset(&fb->app_dsc, 0, sizeof(fb->app_dsc));
    fb->app_active = false;
    fb->app_fullscreen = false;
    fb->app_touch_inside = false;
    fb->ui_touch_inside = false;
    fb->tap_down = false;
    fb->last_tap_ms = 0;
    fb->chrome_overlay_until_ms = 0;
    fb->chrome_overlay_visible = false;
    fb->app_w = fb->app_h = 0;
    if (fb->ui) {
        thyme_ui_hide_app_placeholder(fb->ui);
        thyme_ui_set_active(fb->ui, NULL);
    }
    lv_obj_t *scr = lv_screen_active();
    if (scr) lv_obj_invalidate(scr);
}

static void fb_suspend_active(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb_overlay_ui_close(fb, false);
    fb->pending_app = NULL;
    fb->handoff_pending = false;
    if (fb->app_active && fb->xh && fb->app_current && fb->app_pixels &&
        fb->app_img) {
        fb_bg_push_active(fb);
        return;
    }
    if (fb->app_active || fb->xh) fb_end_handoff(fb);
}

static bool fb_bg_resume(thyme_fbdev_t *fb, int slot)
{
    if (!fb || slot < 0 || slot >= FB_BG_MAX) return false;
    fb_bg_task_t *t = &fb->bg[slot];
    if (!t->used || !t->app || !t->xh || !t->pixels) return false;
    if (fb->app_active || fb->xh) fb_suspend_active(fb);
    if (fb->app_active || fb->xh) return false;

    fb->app_current = t->app;
    fb->xh = t->xh;
    fb->app_pixels = t->pixels;
    fb->app_pixels_direct = t->direct_pixels;
    fb->app_dsc = t->dsc;
    fb->app_x = t->x;
    fb->app_y = t->y;
    fb->app_w = t->w;
    fb->app_h = t->h;
    fb->app_fullscreen = t->fullscreen;
    fb->app_active = true;
    fb->app_touch_inside = false;
    fb->ui_touch_inside = false;
    t->xh = NULL;
    t->pixels = NULL;
    t->direct_pixels = false;
    memset(t, 0, sizeof(*t));
    if (!fb_app_attach_image(fb)) {
        if (fb->xh) {
            thyme_xhandoff_destroy(fb->xh);
            fb->xh = NULL;
        }
        if (!fb->app_pixels_direct) free(fb->app_pixels);
        fb->app_pixels = NULL;
        fb->app_pixels_direct = false;
        memset(&fb->app_dsc, 0, sizeof(fb->app_dsc));
        fb->app_current = NULL;
        fb->app_active = false;
        fb->app_fullscreen = false;
        fb->app_w = fb->app_h = 0;
        if (fb->ui) {
            thyme_ui_hide_app_placeholder(fb->ui);
            thyme_ui_update_app_placeholder(fb->ui,
                    "Cannot allocate app surface", true);
            fb->app_active = true;
        }
        return false;
    }
    if (fb->ui) {
        thyme_ui_hide_app_placeholder(fb->ui);
        thyme_ui_set_active_fullscreen(fb->ui, fb->app_current->name,
                                       fb->app_fullscreen);
        fb_app_keyboard_sync(fb);
    }
    fb_recent_push(fb, fb->app_current);
    return true;
}

static bool fb_app_begin(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app) return false;
    int x = 0, y = 0, w = 0, h = 0;
    fb_app_geometry(fb, app->fullscreen, &x, &y, &w, &h);
    size_t bytes = (size_t)w * (size_t)h * 2U;
    bool direct_pixels = false;
    uint8_t *pixels = NULL;
    if (app->android_app) {
        pixels = thyme_xhandoff_direct_pixels(fb->xh);
        if (!pixels) return false;
        direct_pixels = true;
    } else {
        pixels = calloc(1, bytes);
        if (!pixels) return false;
    }
    memset(&fb->app_dsc, 0, sizeof(fb->app_dsc));
    fb->app_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    fb->app_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    fb->app_dsc.header.w = (uint32_t)w;
    fb->app_dsc.header.h = (uint32_t)h;
    fb->app_dsc.header.stride = (uint32_t)(w * 2);
    fb->app_dsc.data_size = (uint32_t)bytes;
    fb->app_dsc.data = pixels;

    fb->app_pixels = pixels;
    fb->app_pixels_direct = direct_pixels;
    fb->app_x = x;
    fb->app_y = y;
    fb->app_w = w;
    fb->app_h = h;
    fb->app_fullscreen = app->fullscreen;
    fb->app_active = true;
    fb->app_current = app;
    fb->app_touch_inside = false;
    fb->ui_touch_inside = false;

    if (!fb_app_attach_image(fb)) {
        if (!direct_pixels) free(pixels);
        fb->app_pixels = NULL;
        fb->app_pixels_direct = false;
        memset(&fb->app_dsc, 0, sizeof(fb->app_dsc));
        fb->app_active = false;
        fb->app_current = NULL;
        fb->app_w = fb->app_h = 0;
        return false;
    }
    if (fb->ui) {
        thyme_ui_set_active_fullscreen(fb->ui, app->name, app->fullscreen);
        fb_app_keyboard_sync(fb);
    }
    return true;
}

static void fb_app_present(thyme_fbdev_t *fb)
{
    if (fb && fb->app_img) lv_obj_invalidate(fb->app_img);
}

static void fb_route_app_pointer(thyme_fbdev_t *fb)
{
    if (!fb) return;
    if (!fb->app_active) {
        fb->app_touch_inside = false;
        fb->ui_touch_inside = false;
        fb->tap_down = false;
        fb->last_tap_ms = 0;
        return;
    }
    if (fb->overlay_active && fb->overlay) {
        if (fb->ptr_pressed && !fb->tap_down) fb->tap_down = true;
        if (fb->ptr_pressed) {
            if (!fb->app_touch_inside && !fb->ui_touch_inside) {
                if (fb->ui && thyme_ui_app_touch_claimed(fb->ui, fb->ptr_x, fb->ptr_y)) {
                    fb->ui_touch_inside = true;
                } else {
                    fb->app_touch_inside = true;
                }
            }
            if (fb->app_touch_inside && !fb->ui_touch_inside) {
                thyme_media_overlay_pointer(fb->overlay, fb->ptr_x, fb->ptr_y, true);
            }
        } else {
            bool was_app_touch = fb->app_touch_inside && !fb->ui_touch_inside;
            if (was_app_touch) {
                thyme_media_overlay_pointer(fb->overlay, fb->ptr_x, fb->ptr_y, false);
            }
            if (fb->tap_down && was_app_touch) {
                uint64_t now = monotonic_ms();
                int dx = fb->ptr_x - fb->last_tap_x;
                int dy = fb->ptr_y - fb->last_tap_y;
                if (dx < 0) dx = -dx;
                if (dy < 0) dy = -dy;
                if (fb->last_tap_ms > 0 && now - fb->last_tap_ms <= 400U &&
                    dx <= 40 && dy <= 40) {
                    fb->last_tap_ms = 0;
                    fb->chrome_overlay_until_ms = now + 3000U;
                } else {
                    fb->last_tap_ms = now;
                    fb->last_tap_x = fb->ptr_x;
                    fb->last_tap_y = fb->ptr_y;
                }
            }
            fb->tap_down = false;
            fb->app_touch_inside = false;
            fb->ui_touch_inside = false;
        }
        return;
    }
    bool inside = fb->ptr_x >= fb->app_x &&
                  fb->ptr_x < fb->app_x + fb->app_w &&
                  fb->ptr_y >= fb->app_y &&
                  fb->ptr_y < fb->app_y + fb->app_h;
    if (fb->ptr_pressed && !fb->tap_down) fb->tap_down = true;
    if (fb->ptr_pressed) {
        if (!fb->app_touch_inside && !fb->ui_touch_inside) {
            if (fb->ui && thyme_ui_app_touch_claimed(fb->ui, fb->ptr_x, fb->ptr_y)) {
                fb->ui_touch_inside = true;
            } else if (inside && fb->xh) {
                fb->app_touch_inside = true;
            }
        }
        if (fb->app_touch_inside && fb->xh) {
            int lx = fb->ptr_x - fb->app_x;
            int ly = fb->ptr_y - fb->app_y;
            if (lx < 0) lx = 0;
            if (ly < 0) ly = 0;
            if (lx >= fb->app_w) lx = fb->app_w - 1;
            if (ly >= fb->app_h) ly = fb->app_h - 1;
            thyme_xhandoff_pointer(fb->xh, lx, ly, true);
        }
    } else {
        bool was_app_touch = fb->app_touch_inside;
        if (fb->app_touch_inside && fb->xh) {
            int lx = fb->ptr_x - fb->app_x;
            int ly = fb->ptr_y - fb->app_y;
            if (lx < 0) lx = 0;
            if (ly < 0) ly = 0;
            if (lx >= fb->app_w) lx = fb->app_w - 1;
            if (ly >= fb->app_h) ly = fb->app_h - 1;
            thyme_xhandoff_pointer(fb->xh, lx, ly, false);
        }
        if (fb->tap_down && was_app_touch && fb->app_fullscreen) {
            uint64_t now = monotonic_ms();
            int dx = fb->ptr_x - fb->last_tap_x;
            int dy = fb->ptr_y - fb->last_tap_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (fb->last_tap_ms > 0 && now - fb->last_tap_ms <= 400U &&
                dx <= 40 && dy <= 40) {
                fb->last_tap_ms = 0;
                fb->chrome_overlay_until_ms = now + 3000U;
            } else {
                fb->last_tap_ms = now;
                fb->last_tap_x = fb->ptr_x;
                fb->last_tap_y = fb->ptr_y;
            }
        }
        fb->tap_down = false;
        fb->app_touch_inside = false;
        fb->ui_touch_inside = false;
    }
}

static void fb_recent_push(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app || !app->id[0]) return;
    int found = -1;
    for (int i = 0; i < fb->recent_count; i++) {
        if (fb->recent_apps[i] && strcmp(fb->recent_apps[i]->id, app->id) == 0) {
            found = i;
            break;
        }
    }
    if (found == 0) {
        fb->recent_apps[0] = app;
        return;
    }
    if (found > 0) {
        for (int i = found; i < fb->recent_count - 1; i++)
            fb->recent_apps[i] = fb->recent_apps[i + 1];
        fb->recent_count--;
    }
    int top = fb->recent_count;
    if (top >= THYME_TASK_MAX) top = THYME_TASK_MAX - 1;
    for (int i = top; i > 0; i--) fb->recent_apps[i] = fb->recent_apps[i - 1];
    fb->recent_apps[0] = app;
    if (fb->recent_count < THYME_TASK_MAX) fb->recent_count++;
}

static void fb_task_surface(const thyme_fbdev_t *fb, const thyme_app_t *app,
                            const uint8_t **thumb, int *tw, int *th)
{
    *thumb = NULL;
    *tw = *th = 0;
    if (!fb || !app) return;
    if (fb->app_current && fb->app_active && fb->app_pixels &&
        (fb->app_current == app || strcmp(fb->app_current->id, app->id) == 0)) {
        *thumb = fb->app_pixels;
        *tw = fb->app_w;
        *th = fb->app_h;
        return;
    }
    for (int i = 0; i < FB_BG_MAX; i++) {
        const fb_bg_task_t *t = &fb->bg[i];
        if (t->used && t->app && t->pixels &&
            (t->app == app || strcmp(t->app->id, app->id) == 0)) {
            *thumb = t->pixels;
            *tw = t->w;
            *th = t->h;
            return;
        }
    }
}

static int fb_recents_tasks(const thyme_fbdev_t *fb, thyme_task_t *tasks, int max)
{
    int n = 0;
    if (!fb || !tasks) return 0;
    for (int i = 0; i < fb->recent_count && n < max; i++) {
        const thyme_app_t *app = fb->recent_apps[i];
        if (!app) continue;
        memset(&tasks[n], 0, sizeof(tasks[n]));
        tasks[n].id = (unsigned long)(uintptr_t)app;
        tasks[n].title = app->name;
        tasks[n].app = app;
        const uint8_t *thumb = NULL;
        int tw = 0, th = 0;
        fb_task_surface(fb, app, &thumb, &tw, &th);
        tasks[n].thumb = thumb;
        tasks[n].thumb_w = tw;
        tasks[n].thumb_h = th;
        n++;
    }
    return n;
}

static bool fb_start_handoff_for(thyme_fbdev_t *fb, const thyme_app_t *app,
                                 int w, int h, char *err, size_t err_n)
{
    const char *disp = fb->xdisplay[0] ? fb->xdisplay : ":1";
    const char *p = disp;
    if (*p == ':') p++;
    int base = atoi(p);
    if (base <= 0) base = 1;
    for (int off = 0; off < FB_BG_MAX + 3; off++) {
        char name[32];
        snprintf(name, sizeof(name), ":%d", base + off);
        thyme_xhandoff_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.app = app;
        cfg.display_name = name;
        cfg.server_cmd = fb->xserver_cmd[0] ? fb->xserver_cmd : NULL;
        cfg.width = w;
        cfg.height = h;
        cfg.screen_width = fb->width;
        cfg.screen_height = fb->height;
        cfg.direct = app && app->android_app;
        /* Xvfb on slow ARMv6 hardware can take several seconds to initialise;
         * the first XOpenDisplay() probe may also block until the socket is
         * ready and then return NULL, so allow ample headroom. */
        cfg.startup_timeout_ms = 20000;
        fb->xh = thyme_xhandoff_start(&cfg, err, err_n);
        if (fb->xh) return true;
        if (!strstr(err, "already active")) return false;
    }
    return false;
}

static void fb_process_handoff(thyme_fbdev_t *fb)
{
    if (!fb || !fb->handoff_pending) return;
    fb->handoff_pending = false;
    const thyme_app_t *app = fb->pending_app;
    fb->pending_app = NULL;
    if (!app) return;
    fb_recent_push(fb, app);
    if (fb->handoff_cb) {
        fb->handoff_cb(fb->handoff_ud, app, app->fullscreen);
        return;
    }
    if (!fb->ui) return;
    if (fb->app_active && fb->xh && fb->app_current &&
        strcmp(fb->app_current->id, app->id) == 0)
        return;
    int bg = fb_bg_find_id(fb, app->id);
    if (bg >= 0) fb->bg[bg].last_used = ++fb->bg_clock;
    fb_suspend_active(fb);
    if (bg >= 0 && fb_bg_resume(fb, bg)) return;
    if (fb->app_active || fb->xh) fb_end_handoff(fb);
    int gx = 0, gy = 0, gw = 0, gh = 0;
    fb_app_geometry(fb, app->fullscreen, &gx, &gy, &gw, &gh);
    fb->app_x = gx;
    fb->app_y = gy;
    fb->app_w = gw;
    fb->app_h = gh;
    fb->app_fullscreen = app->fullscreen;
    fb->app_touch_inside = false;
    thyme_ui_show_app_placeholder(fb->ui, app, "Starting Xorg app...", gx, gy, gw, gh);

    char err[192];
    if (!fb_start_handoff_for(fb, app, gw, gh, err, sizeof(err))) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Xorg handoff unavailable\n%s", err);
        thyme_ui_update_app_placeholder(fb->ui, msg, true);
        /* Keep the placeholder as the active surface so Back/Home returns. */
        fb->app_active = true;
        THYME_LOG_ERR("fbdev: Xorg handoff failed for '%s': %s", app->name, err);
        return;
    }
    if (!fb_app_begin(fb, app)) {
        THYME_LOG_ERR("fbdev: cannot allocate app surface for '%s'", app->name);
        thyme_xhandoff_destroy(fb->xh);
        fb->xh = NULL;
        fb->app_active = true;
        thyme_ui_update_app_placeholder(fb->ui, "Cannot allocate app surface", true);
        return;
    }
    THYME_LOG_INFO("fbdev: handed off '%s' (%dx%d, %s)", app->name,
                   fb->app_w, fb->app_h,
                   app->fullscreen ? "fullscreen" : "status bar visible");
}

static void fb_process_theme_switch(thyme_fbdev_t *fb)
{
    if (!fb || !fb->theme_switch_pending) return;
    fb->theme_switch_pending = false;
    char dir[THYME_THEME_PATH_MAX];
    copy_path(dir, sizeof(dir), fb->pending_theme_dir);
    if (fb->theme_switch_cb) fb->theme_switch_cb(fb->theme_switch_ud, dir);
}

static void fb_claim_console(thyme_fbdev_t *fb)
{
    if (!fb || fb->console_done) return;
    fb->console_done = true;
    if (!fb->claim_console) return;
    if (getenv("THYMEWM_NO_CONSOLE_RELEASE")) return;

    fb->console_fd = open("/dev/tty0", O_RDWR);
    if (fb->console_fd >= 0) {
        /* Stop fbcon/VT cursor blinking over the LVGL framebuffer. */
        if (ioctl(fb->console_fd, KDSETMODE, KD_GRAPHICS) == 0) {
            THYME_LOG_INFO("fbdev: console switched to KD_GRAPHICS");
        }
    }
    DIR *d = opendir("/sys/class/vtconsole");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "vtcon", 5) != 0) continue;
            char path[320], name[128];
            snprintf(path, sizeof(path), "/sys/class/vtconsole/%s/name", ent->d_name);
            FILE *f = fopen(path, "r");
            if (!f) continue;
            bool ok = fgets(name, sizeof(name), f) != NULL;
            fclose(f);
            if (!ok || !strstr(name, "frame buffer")) continue;
            snprintf(path, sizeof(path), "/sys/class/vtconsole/%s/bind", ent->d_name);
            f = fopen(path, "r");
            if (!f) continue;
            int b = fgetc(f);
            fclose(f);
            if (b == '0') continue;
            f = fopen(path, "w");
            if (!f) continue;
            if (fputs("0", f) >= 0) {
                THYME_LOG_INFO("fbdev: unbound %s", ent->d_name);
            }
            fclose(f);
        }
        closedir(d);
    }
    if (fb->console_fd >= 0) {
        (void)ioctl(fb->console_fd, KDSETMODE, KD_GRAPHICS);
    }
}

static void fb_keep_awake(thyme_fbdev_t *fb)
{
    if (!fb) return;
    /* Re-assert graphics mode in case a VT switch or console helper resets it. */
    if (fb->console_fd >= 0) {
        (void)ioctl(fb->console_fd, KDSETMODE, KD_GRAPHICS);
    }
    if (fb->blank_fd < 0 && !fb->blank_failed) {
        fb->blank_fd = open("/sys/class/graphics/fb0/blank", O_RDWR);
        if (fb->blank_fd < 0) {
            fb->blank_failed = true;
            return;
        }
    }
    if (fb->blank_fd < 0) return;
    if (lseek(fb->blank_fd, 0, SEEK_SET) < 0) return;
    char b = 0;
    if (read(fb->blank_fd, &b, 1) == 1 && b != '0') {
        if (lseek(fb->blank_fd, 0, SEEK_SET) >= 0) {
            ssize_t r = write(fb->blank_fd, "0", 1);
            (void)r;
        }
    }
}

static lv_display_rotation_t rotation_enum(int deg)
{
    switch (deg) {
    case 90: return LV_DISPLAY_ROTATION_90;
    case 180: return LV_DISPLAY_ROTATION_180;
    case 270: return LV_DISPLAY_ROTATION_270;
    default: return LV_DISPLAY_ROTATION_0;
    }
}

static void fb_set_rotation(thyme_fbdev_t *fb, int deg)
{
    if (!fb || !fb->disp || deg == fb->rotation_deg) return;
    if (fb->app_active || fb->xh || fb->handoff_pending || fb_bg_any(fb)) return;
    fb->rotation_deg = deg;
    fb->recents_open = false;
    lv_display_set_rotation(fb->disp, rotation_enum(deg));
    fb->width = (int)lv_display_get_horizontal_resolution(fb->disp);
    fb->height = (int)lv_display_get_vertical_resolution(fb->disp);
    fb_update_pointer(fb);
    THYME_LOG_INFO("fbdev: rotated to %d degrees (%dx%d)", deg, fb->width, fb->height);
    if (fb->rotation_cb) fb->rotation_cb(fb->rotation_ud, deg);
    lv_obj_t *scr = lv_screen_active();
    if (scr) lv_obj_invalidate(scr);
}

static void fb_process_orientation(thyme_fbdev_t *fb, uint64_t now)
{
    if (!fb || !fb->auto_rotate || !fb->orient) return;
    if (now < fb->orient_next_ms) return;
    fb->orient_next_ms = now + 200U;
    int x = 0, y = 0, z = 0;
    if (!thyme_orient_read(fb->orient, &x, &y, &z)) return;
    int rot = thyme_orient_rotation_from_xyz(x, y, z);
    if (rot < 0) {
        /* Flat on a table: keep the current orientation. */
        fb->orient_candidate = -1;
        fb->orient_count = 0;
    } else if (rot == fb->rotation_deg) {
        fb->orient_candidate = -1;
        fb->orient_count = 0;
        fb->desired_rotation = rot;
    } else {
        if (fb->orient_candidate == rot) fb->orient_count++;
        else {
            fb->orient_candidate = rot;
            fb->orient_count = 1;
        }
        if (fb->orient_count >= 3) fb->desired_rotation = rot;
    }
    if (fb->desired_rotation != fb->rotation_deg &&
        !fb->app_active && !fb->xh && !fb->handoff_pending &&
        !fb_bg_any(fb) &&
        !fb->key_capture_active && !fb->theme_switch_pending) {
        fb_set_rotation(fb, fb->desired_rotation);
    }
}

thyme_fbdev_t *thyme_fbdev_create(const thyme_theme_t *theme,
                                  const thyme_fbdev_config_t *cfg)
{
    if (!theme) return NULL;
    thyme_fbdev_config_t defaults;
    if (!cfg) {
        thyme_fbdev_config_defaults(&defaults);
        cfg = &defaults;
    }
    g_fb_stop_requested = 0;

    thyme_fbdev_t *fb = calloc(1, sizeof(*fb));
    if (!fb) return NULL;
    fb->theme = theme;
    fb->overlay = thyme_media_overlay_create();
    fb->touch_fd = -1;
    fb->keypad_fd = -1;
    fb->power_fd = -1;
    fb->blank_fd = -1;
    fb->console_fd = -1;
    fb->key_capture_action = -1;
    fb->running = true;
    fb->claim_console = cfg->claim_console;
    fb->rotation_deg = cfg->rotation_deg;
    fb->auto_rotate = cfg->rotation_deg < 0;
    fb->desired_rotation = fb->rotation_deg;
    fb->touch_swap_axes = cfg->touch_swap_axes;
    fb->touch_invert_x = cfg->touch_invert_x;
    fb->touch_invert_y = cfg->touch_invert_y;
    copy_path(fb->fb_path, sizeof(fb->fb_path), cfg->fb_path ? cfg->fb_path : "/dev/fb0");
    copy_path(fb->touch_path, sizeof(fb->touch_path), cfg->touch_path ? cfg->touch_path : "");
    copy_path(fb->keypad_path, sizeof(fb->keypad_path), cfg->keypad_path ? cfg->keypad_path : "");
    copy_path(fb->xserver_cmd, sizeof(fb->xserver_cmd), cfg->xserver_cmd ? cfg->xserver_cmd : "");
    copy_path(fb->xdisplay, sizeof(fb->xdisplay), cfg->xdisplay ? cfg->xdisplay : ":1");

    thyme_keymap_defaults(&fb->keymap);
    {
        char kerr[160];
        if (!thyme_keymap_load(&fb->keymap, kerr, sizeof(kerr))) {
            THYME_LOG_WARN("button map: %s (using defaults)", kerr);
        }
    }
    fb->virtual_nav = thyme_settings_virtual_nav_load();

    lv_init();
    fb->lv_ready = true;

    fb->disp = lv_linux_fbdev_create();
    if (!fb->disp) {
        THYME_LOG_ERR("fbdev: cannot create LVGL framebuffer display");
        thyme_fbdev_destroy(fb);
        return NULL;
    }
    if (lv_linux_fbdev_set_file(fb->disp, fb->fb_path) != LV_RESULT_OK) {
        THYME_LOG_ERR("fbdev: cannot open framebuffer '%s'", fb->fb_path);
        thyme_fbdev_destroy(fb);
        return NULL;
    }
    if (fb->auto_rotate) {
        fb->orient = thyme_orient_create();
        int initial_rotation = 0;
        if (fb->orient) {
            int ox = 0, oy = 0, oz = 0;
            if (thyme_orient_read(fb->orient, &ox, &oy, &oz)) {
                int r = thyme_orient_rotation_from_xyz(ox, oy, oz);
                if (r >= 0) initial_rotation = r;
                THYME_LOG_INFO("fbdev: orientation sensor ready (x=%d y=%d z=%d -> %d deg)",
                               ox, oy, oz, initial_rotation);
            }
        } else {
            THYME_LOG_INFO("fbdev: no orientation sensor, using rotation 0");
        }
        fb->rotation_deg = initial_rotation;
        fb->desired_rotation = initial_rotation;
    }
    fb->orient_next_ms = monotonic_ms() + 250U;
    if (fb->rotation_deg == 90 || fb->rotation_deg == 180 || fb->rotation_deg == 270) {
        lv_display_set_rotation(fb->disp, rotation_enum(fb->rotation_deg));
    }
    fb->width = (int)lv_display_get_horizontal_resolution(fb->disp);
    fb->height = (int)lv_display_get_vertical_resolution(fb->disp);
    if (fb->rotation_deg == 90 || fb->rotation_deg == 270) {
        fb->panel_w = fb->height;
        fb->panel_h = fb->width;
    } else {
        fb->panel_w = fb->width;
        fb->panel_h = fb->height;
    }
    if (fb->width < 160 || fb->height < 160) {
        THYME_LOG_ERR("fbdev: %dx%d framebuffer is too small for the shell",
                      fb->width, fb->height);
        thyme_fbdev_destroy(fb);
        return NULL;
    }

    /* Open evdev devices. Missing touch/keys are non-fatal for bring-up. */
    fb->touch_fd = open_evdev(fb->touch_path);
    if (fb->touch_fd < 0) {
        THYME_LOG_WARN("fbdev: touch '%s' unavailable: %s", fb->touch_path, strerror(errno));
    }
    if (strcmp(fb->keypad_path, fb->touch_path) != 0) {
        fb->keypad_fd = open_evdev(fb->keypad_path);
    }
    if (fb->keypad_fd < 0 && strcmp(fb->keypad_path, fb->touch_path) != 0) {
        THYME_LOG_WARN("fbdev: keypad '%s' unavailable: %s", fb->keypad_path, strerror(errno));
    }
    fb->power_fd = open_motus_power_key(fb->touch_fd, fb->keypad_fd);
    int fallback_max_x = fb->panel_w - 1;
    int fallback_max_y = fb->panel_h - 1;
    query_abs_range(fb->touch_fd, ABS_X, &fb->raw_min_x, &fb->raw_max_x,
                    0, fallback_max_x);
    query_abs_range(fb->touch_fd, ABS_Y, &fb->raw_min_y, &fb->raw_max_y,
                    0, fallback_max_y);
    fb_update_pointer(fb);

    fb->pointer = lv_indev_create();
    if (fb->pointer) {
        lv_indev_set_type(fb->pointer, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(fb->pointer, fb_pointer_read_cb);
        lv_indev_set_user_data(fb->pointer, fb);
    } else {
        THYME_LOG_WARN("fbdev: cannot create LVGL pointer input");
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_fb_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGCHLD, SIG_DFL);

    THYME_LOG_INFO("fbdev: ready on %s: %dx%d (rotate %d), theme '%s'",
                   fb->fb_path, fb->width, fb->height, fb->rotation_deg, theme->name);
    return fb;
}

void thyme_fbdev_attach_ui(thyme_fbdev_t *fb, thyme_ui_t *ui)
{
    if (!fb) return;
    fb->ui = ui;
    if (ui) thyme_ui_set_active(ui, NULL);
}

static void fb_refresh_recents(thyme_fbdev_t *fb)
{
    if (!fb || !fb->recents_open || !fb->ui) return;
    thyme_task_t tasks[THYME_TASK_MAX];
    int n = fb_recents_tasks(fb, tasks, THYME_TASK_MAX);
    thyme_ui_show_recents(fb->ui, tasks, n);
}

static void fb_process_background(thyme_fbdev_t *fb)
{
    if (!fb) return;
    bool removed = false;
    for (int i = 0; i < FB_BG_MAX; i++) {
        fb_bg_task_t *t = &fb->bg[i];
        if (!t->used || !t->xh) continue;
        bool changed = false;
        if (!thyme_xhandoff_tick(t->xh, NULL, &changed)) {
            const char *name = t->app ? t->app->name : "?";
            fb_bg_clear_app(t);
            removed = true;
            THYME_LOG_INFO("fbdev: background app '%s' exited", name);
        }
    }
    if (removed) fb_refresh_recents(fb);
}

void thyme_fbdev_run(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb_claim_console(fb);
    uint64_t next_awake_ms = 0;

    while (fb->running && !g_fb_stop_requested) {
        uint64_t now = monotonic_ms();
        if (now >= next_awake_ms) {
            fb_keep_awake(fb);
            next_awake_ms = now + 2000U;
        }

        fb_input_poll(fb);
        fb_overlay_poll(fb, monotonic_ms());
        fb_route_app_pointer(fb);
        fb_process_keys(fb);
        fb_tick_home_hold(fb);
        fb_process_theme_switch(fb);
        if (!fb->running || g_fb_stop_requested) break;

        if (fb->app_active && fb->xh) {
            bool changed = false;
            if (!thyme_xhandoff_tick(fb->xh, fb->app_pixels, &changed)) {
                THYME_LOG_INFO("fbdev: app handoff ended; returning to shell");
                fb_end_handoff(fb);
            } else if (changed) {
                fb_app_present(fb);
            }
        }
        if (fb->xh && !fb->overlay_active) {
            bool kb_wanted = false;
            if (thyme_xhandoff_take_keyboard_request(fb->xh, &kb_wanted) && fb->ui)
                thyme_ui_app_keyboard(fb->ui, kb_wanted);
        }
        {
            bool fullscreen_now = fb->overlay_active ||
                (fb->app_active && fb->xh && fb->app_fullscreen);
            bool show = fullscreen_now && now < fb->chrome_overlay_until_ms;
            if (show != fb->chrome_overlay_visible) {
                fb->chrome_overlay_visible = show;
                if (fb->ui && fullscreen_now)
                    thyme_ui_set_fullscreen_chrome(fb->ui, show);
            }
        }

        if (g_thymewm_reload_apps && !fb->app_active && !fb->xh &&
            !fb->handoff_pending) {
            g_thymewm_reload_apps = 0;
            if (fb->apps_reload_cb) fb->apps_reload_cb(fb->apps_reload_ud);
        }

        uint32_t idle = lv_timer_handler();
        fb_process_background(fb);
        fb_process_theme_switch(fb);
        fb_process_orientation(fb, monotonic_ms());
        fb_process_handoff(fb);
        if (!fb->running || g_fb_stop_requested) break;
        if (fb->theme_switch_pending) continue;

        struct pollfd pfds[] = {
            {.fd = fb->touch_fd, .events = POLLIN},
            {.fd = fb->keypad_fd, .events = POLLIN},
            {.fd = fb->power_fd, .events = POLLIN},
        };

        int timeout;
        if (idle == LV_NO_TIMER_READY) timeout = 1000;
        else timeout = (idle > 1000U) ? 1000 : (int)idle;
        if (fb->app_active && timeout > 40) timeout = 40;
        if (fb->home_key_down && !fb->home_key_triggered) {
            uint64_t now = monotonic_ms();
            uint64_t left = fb->home_key_deadline_ms > now ?
                            fb->home_key_deadline_ms - now : 0;
            if (left < (uint64_t)(timeout < 0 ? 1000 : timeout))
                timeout = (int)left;
        }
        int rc = poll(pfds, sizeof(pfds) / sizeof(pfds[0]), timeout);
        if (rc < 0 && errno != EINTR) {
            THYME_LOG_ERR("fbdev: poll failed: %s", strerror(errno));
            break;
        }
    }
}

void thyme_fbdev_request_stop(thyme_fbdev_t *fb)
{
    if (fb) fb->running = false;
    g_fb_stop_requested = 1;
}

void thyme_fbdev_destroy(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb->running = false;
    fb_overlay_ui_close(fb, false);
    if (fb->overlay) {
        thyme_media_overlay_destroy(fb->overlay);
        fb->overlay = NULL;
    }
    if (fb->orient) {
        thyme_orient_destroy(fb->orient);
        fb->orient = NULL;
    }
    if (fb->xh) {
        thyme_xhandoff_destroy(fb->xh);
        fb->xh = NULL;
    }
    for (int i = 0; i < FB_BG_MAX; i++) {
        if (fb->bg[i].used) fb_bg_clear_app(&fb->bg[i]);
    }
    if (fb->touch_fd >= 0) close(fb->touch_fd);
    if (fb->keypad_fd >= 0) close(fb->keypad_fd);
    if (fb->power_fd >= 0) close(fb->power_fd);
    if (fb->blank_fd >= 0) close(fb->blank_fd);
    if (fb->console_fd >= 0) close(fb->console_fd);
    if (fb->lv_ready) {
        if (fb->disp) {
            lv_display_delete(fb->disp);
            fb->disp = NULL;
        }
        lv_deinit();
        fb->lv_ready = false;
    }
    if (!fb->app_pixels_direct) free(fb->app_pixels);
    fb->app_pixels = NULL;
    free(fb);
}

void thyme_fbdev_set_theme_switch_handler(thyme_fbdev_t *fb,
                                          thyme_fbdev_theme_switch_fn cb,
                                          void *userdata)
{
    if (!fb) return;
    fb->theme_switch_cb = cb;
    fb->theme_switch_ud = userdata;
}

void thyme_fbdev_set_rotation_handler(thyme_fbdev_t *fb,
                                      thyme_fbdev_rotation_fn cb,
                                      void *userdata)
{
    if (!fb) return;
    fb->rotation_cb = cb;
    fb->rotation_ud = userdata;
}

void thyme_fbdev_set_apps_reload_handler(thyme_fbdev_t *fb,
                                         thyme_fbdev_apps_reload_fn cb,
                                         void *userdata)
{
    if (!fb) return;
    fb->apps_reload_cb = cb;
    fb->apps_reload_ud = userdata;
}

void thyme_fbdev_queue_theme_switch(thyme_fbdev_t *fb, const char *theme_dir)
{
    if (!fb || !theme_dir || !theme_dir[0]) return;
    copy_path(fb->pending_theme_dir, sizeof(fb->pending_theme_dir), theme_dir);
    fb->theme_switch_pending = true;
}

void thyme_fbdev_retarget_theme(thyme_fbdev_t *fb, const thyme_theme_t *theme)
{
    if (!fb || !theme) return;
    fb->theme = theme;
}

void thyme_fbdev_open_app(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app) return;
    fb->pending_app = app;
    fb->handoff_pending = true;
    THYME_LOG_INFO("fbdev: app '%s' queued for Xorg handoff (%s)",
                   app->name, app->fullscreen ? "fullscreen" : "status bar");
}

void thyme_fbdev_app_key(thyme_fbdev_t *fb, thyme_ui_key_t key, const char *text)
{
    if (!fb || !fb->xh || fb->overlay_active) return;
    switch (key) {
    case THYME_UI_KEY_TEXT:
        if (text) thyme_xhandoff_text(fb->xh, text);
        break;
    case THYME_UI_KEY_BACKSPACE:
        thyme_xhandoff_key(fb->xh, KEY_BACKSPACE, true);
        thyme_xhandoff_key(fb->xh, KEY_BACKSPACE, false);
        break;
    case THYME_UI_KEY_ENTER:
        thyme_xhandoff_key(fb->xh, KEY_ENTER, true);
        thyme_xhandoff_key(fb->xh, KEY_ENTER, false);
        break;
    case THYME_UI_KEY_ESCAPE:
        thyme_xhandoff_key(fb->xh, KEY_ESC, true);
        thyme_xhandoff_key(fb->xh, KEY_ESC, false);
        break;
    case THYME_UI_KEY_LEFT:
        thyme_xhandoff_key(fb->xh, KEY_LEFT, true);
        thyme_xhandoff_key(fb->xh, KEY_LEFT, false);
        break;
    case THYME_UI_KEY_RIGHT:
        thyme_xhandoff_key(fb->xh, KEY_RIGHT, true);
        thyme_xhandoff_key(fb->xh, KEY_RIGHT, false);
        break;
    default:
        break;
    }
}

void thyme_fbdev_app_menu(thyme_fbdev_t *fb)
{
    if (!fb || !fb->app_active) return;
    if (fb->overlay_active && fb->overlay) {
        thyme_media_overlay_key(fb->overlay, KEY_MENU, true);
        thyme_media_overlay_key(fb->overlay, KEY_MENU, false);
        return;
    }
    if (!fb->xh) return;
    thyme_xhandoff_app_menu(fb->xh);
}

static void fb_recent_remove(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app) return;
    int out = 0;
    for (int i = 0; i < fb->recent_count; i++) {
        const thyme_app_t *a = fb->recent_apps[i];
        if (a && (a == app || strcmp(a->id, app->id) == 0)) continue;
        fb->recent_apps[out++] = a;
    }
    fb->recent_count = out;
}

void thyme_fbdev_show_home(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb->recents_open = false;
    fb_suspend_active(fb);
    if (fb->ui) thyme_ui_set_active(fb->ui, NULL);
}

void thyme_fbdev_back(thyme_fbdev_t *fb)
{
    if (!fb) return;
    if (fb->recents_open) {
        thyme_fbdev_close_recents(fb);
        return;
    }
    if (fb->overlay_active && fb->overlay) {
        thyme_media_overlay_request_close(fb->overlay);
        return;
    }
    if (fb->app_active || fb->xh || fb->handoff_pending) {
        thyme_fbdev_show_home(fb);
        return;
    }
    if (fb->ui && thyme_ui_handle_back(fb->ui)) return;
    thyme_fbdev_show_home(fb);
}

void thyme_fbdev_note_recent(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    fb_recent_push(fb, app);
}

void thyme_fbdev_forget_recent(thyme_fbdev_t *fb, const thyme_app_t *app)
{
    if (!fb || !app) return;
    fb_recent_remove(fb, app);
    fb_refresh_recents(fb);
}

void thyme_fbdev_toggle_recents(thyme_fbdev_t *fb)
{
    if (!fb || !fb->ui) return;
    if (fb->recents_open) {
        thyme_fbdev_close_recents(fb);
        return;
    }
    fb_suspend_active(fb);
    thyme_task_t tasks[THYME_TASK_MAX];
    int n = fb_recents_tasks(fb, tasks, THYME_TASK_MAX);
    fb->recents_open = true;
    thyme_ui_show_recents(fb->ui, tasks, n);
}

void thyme_fbdev_close_recents(thyme_fbdev_t *fb)
{
    if (!fb) return;
    fb->recents_open = false;
    if (fb->ui) thyme_ui_set_active(fb->ui, NULL);
}

void thyme_fbdev_activate_task(thyme_fbdev_t *fb, unsigned long id)
{
    if (!fb || !fb->ui) return;
    const thyme_app_t *app = (const thyme_app_t *)(uintptr_t)id;
    fb->recents_open = false;
    if (!app) {
        fb_suspend_active(fb);
        thyme_ui_set_active(fb->ui, NULL);
        return;
    }
    if (thyme_app_is_internal(app->id)) {
        fb_suspend_active(fb);
        thyme_ui_set_active(fb->ui, NULL);
        thyme_ui_open_internal_app(fb->ui, app);
        return;
    }
    if (fb->app_active && fb->app_current &&
        strcmp(fb->app_current->id, app->id) == 0) {
        thyme_ui_set_active_fullscreen(fb->ui, fb->app_current->name,
                                       fb->app_fullscreen);
        return;
    }
    fb_suspend_active(fb);
    int slot = fb_bg_find_id(fb, app->id);
    if (slot >= 0 && fb_bg_resume(fb, slot)) return;
    thyme_fbdev_open_app(fb, app);
}

void thyme_fbdev_close_task(thyme_fbdev_t *fb, unsigned long id)
{
    if (!fb) return;
    const thyme_app_t *app = (const thyme_app_t *)(uintptr_t)id;
    if (!app) return;
    if (fb->app_current &&
        (fb->app_current == app || strcmp(fb->app_current->id, app->id) == 0) &&
        (fb->app_active || fb->xh)) {
        fb_end_handoff(fb);
    }
    fb_bg_remove(fb, app);
    fb_recent_remove(fb, app);
    fb_refresh_recents(fb);
}

void thyme_fbdev_close_all_tasks(thyme_fbdev_t *fb)
{
    if (!fb) return;
    for (int i = 0; i < FB_BG_MAX; i++) {
        if (fb->bg[i].used) fb_bg_clear_app(&fb->bg[i]);
    }
    if (fb->app_active || fb->xh) fb_end_handoff(fb);
    fb->recent_count = 0;
    if (fb->recents_open) thyme_fbdev_close_recents(fb);
}

void thyme_fbdev_set_handoff_handler(thyme_fbdev_t *fb,
                                     thyme_fbdev_handoff_fn cb, void *userdata)
{
    if (!fb) return;
    fb->handoff_cb = cb;
    fb->handoff_ud = userdata;
}

void thyme_fbdev_begin_key_capture(thyme_fbdev_t *fb, int action)
{
    if (!fb || action < 0 || action >= THYME_ACTION_COUNT) return;
    fb->key_capture_active = true;
    fb->key_capture_action = action;
}

void thyme_fbdev_cancel_key_capture(thyme_fbdev_t *fb)
{
    if (!fb || !fb->key_capture_active) return;
    fb_finish_key_capture(fb, 0, true);
}

void thyme_fbdev_reset_keymap(thyme_fbdev_t *fb)
{
    if (!fb) return;
    thyme_keymap_defaults(&fb->keymap);
    char err[160];
    if (!thyme_keymap_save(&fb->keymap, err, sizeof(err))) {
        THYME_LOG_WARN("button map: %s", err);
    }
    if (fb->ui) thyme_ui_settings_refresh(fb->ui);
    THYME_LOG_INFO("button map reset to defaults");
}

void thyme_fbdev_keymap_label(const thyme_fbdev_t *fb, int action,
                              char *out, size_t cap)
{
    if (!fb) {
        if (out && cap) out[0] = '\0';
        return;
    }
    thyme_keymap_format_action(&fb->keymap, action, out, cap);
}

bool thyme_fbdev_virtual_nav_enabled(const thyme_fbdev_t *fb)
{
    return fb && fb->virtual_nav;
}

bool thyme_fbdev_has_hardware_keyboard(const thyme_fbdev_t *fb)
{
    if (!fb || fb->keypad_fd < 0) return false;
    unsigned long bits[(KEY_MAX / (8 * sizeof(unsigned long))) + 1];
    memset(bits, 0, sizeof(bits));
    if (ioctl(fb->keypad_fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) < 0) return false;
#define FB_KEY_BIT(k) \
    ((bits[(k) / (8 * sizeof(unsigned long))] >> ((k) % (8 * sizeof(unsigned long)))) & 1UL)
    /* A full keyboard has letters and a space bar; phone keypads do not. */
    return FB_KEY_BIT(KEY_A) && FB_KEY_BIT(KEY_Z) && FB_KEY_BIT(KEY_SPACE) &&
           FB_KEY_BIT(KEY_ENTER);
#undef FB_KEY_BIT
}

void thyme_fbdev_set_virtual_nav(thyme_fbdev_t *fb, bool enabled)
{
    if (!fb) return;
    fb->virtual_nav = enabled;
    fb->key_capture_active = false;
    fb->key_capture_action = -1;
    char err[160];
    if (!thyme_settings_virtual_nav_save(enabled, err, sizeof(err))) {
        THYME_LOG_WARN("settings: %s", err);
    }
    thyme_fbdev_retarget_theme(fb, fb->theme);
    THYME_LOG_INFO("virtual navigation bar %s", enabled ? "enabled" : "disabled");
}
