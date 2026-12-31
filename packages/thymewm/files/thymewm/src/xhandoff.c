#include "xhandoff.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <xcb/xcb.h>
#include <xcb/xtest.h>

#include "direct_surface.h"
#include "log.h"

#define XH_DEFAULT_SERVER_CMD \
    "Xvfb :{display} -screen 0 {width}x{height}x16 -nolisten tcp -ac -noreset -br"
#define XH_CAPTURE_INTERVAL_MS 60U

struct thyme_xhandoff {
    Display *dpy;
    xcb_connection_t *xcb;
    Window root;
    xcb_window_t xroot;
    Window client;
    Atom wm_protocols;
    Atom wm_delete_window;

    char display_name[64];
    char display_num[32];
    int width;
    int height;

    pid_t server_pid;
    pid_t app_pid;
    bool app_exited;
    bool server_exited;
    bool running;
    bool first_capture;
    uint64_t last_capture_ms;
    uint32_t last_hash;

    int last_ptr_x;
    int last_ptr_y;
    bool last_ptr_down;
    bool last_ptr_valid;

    bool direct;
    char direct_path[128];
    int direct_fd;
    uint8_t *direct_map;
    size_t direct_size;
    thyme_surf_header_t *direct_hdr;
    uint32_t direct_last_frame;
    uint32_t direct_last_kb_seq;
};

static uint64_t xh_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static bool xh_fail(char *err, size_t cap, const char *fmt, ...)
{
    if (err && cap > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return false;
}

static int xh_x_error(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    return 0;
}

static pid_t xh_spawn_shell(const char *cmd, const char *display)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        if (display) setenv("DISPLAY", display, 1);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    return pid;
}

/* The Backflip ADP5588 keyboard needs its Alt-layer XKB layout ("motus").
 * Xvfb boots with the default US layout, so apply the installed motus layout
 * before starting the app when that layout is present on the target. */
static void xh_apply_target_keymap(thyme_xhandoff_t *xh)
{
    if (!xh || !xh->display_name[0]) return;
    if (access("/usr/share/X11/xkb/symbols/motus", R_OK) != 0) return;
    const char *tool = access("/usr/bin/setxkbmap", X_OK) == 0
                           ? "/usr/bin/setxkbmap"
                           : "setxkbmap";
    pid_t p = fork();
    if (p < 0) return;
    if (p == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execlp(tool, "setxkbmap", "-display", xh->display_name,
               "-layout", "motus", (char *)NULL);
        _exit(127);
    }
    int status = 0;
    while (waitpid(p, &status, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        THYME_LOG_INFO("handoff: applied XKB layout 'motus' on %s", xh->display_name);
    } else {
        THYME_LOG_WARN("handoff: could not apply XKB layout 'motus' on %s", xh->display_name);
    }
}

static pid_t xh_spawn_app(const thyme_app_t *app, const char *display,
                          const char *direct_path, int direct_w, int direct_h,
                          int screen_w, int screen_h)
{
    if (!app || app->argc < 1) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        if (direct_path && direct_path[0]) {
            setenv("THYMEWM_SURFACE_PATH", direct_path, 1);
            char num[24];
            snprintf(num, sizeof(num), "%d", direct_w);
            setenv("THYMEWM_SURFACE_W", num, 1);
            snprintf(num, sizeof(num), "%d", direct_h);
            setenv("THYMEWM_SURFACE_H", num, 1);
            if (screen_w > 0 && screen_h > 0) {
                snprintf(num, sizeof(num), "%d", screen_w);
                setenv("THYMEWM_SCREEN_WIDTH", num, 1);
                snprintf(num, sizeof(num), "%d", screen_h);
                setenv("THYMEWM_SCREEN_HEIGHT", num, 1);
            }
            unsetenv("DISPLAY");
        } else {
            setenv("DISPLAY", display, 1);
        }
        char *argv[THYME_APP_EXEC_MAX + 1];
        for (int i = 0; i < app->argc && i < THYME_APP_EXEC_MAX; i++) {
            argv[i] = (char *)app->exec[i];
        }
        argv[app->argc] = NULL;
        execvp(argv[0], argv);
        _exit(127);
    }
    return pid;
}

static bool xh_child_exit(pid_t *pid, bool *was_running)
{
    if (*pid <= 0) return true;
    int status = 0;
    pid_t r = waitpid(*pid, &status, WNOHANG);
    if (r == *pid) {
        *pid = 0;
        if (was_running) *was_running = false;
        return true;
    }
    if (r < 0 && errno == ECHILD) {
        *pid = 0;
        if (was_running) *was_running = false;
        return true;
    }
    return false;
}

static void xh_kill_group(pid_t *pid, bool graceful)
{
    if (!pid || *pid <= 0) return;
    pid_t p = *pid;
    if (graceful) {
        kill(-p, SIGTERM);
        kill(p, SIGTERM);
        for (int i = 0; i < 20; i++) {
            int status = 0;
            pid_t r = waitpid(p, &status, WNOHANG);
            if (r == p || (r < 0 && errno == ECHILD)) {
                *pid = 0;
                return;
            }
            usleep(10000);
        }
    }
    kill(-p, SIGKILL);
    kill(p, SIGKILL);
    int status = 0;
    while (waitpid(p, &status, 0) < 0 && errno == EINTR) {}
    *pid = 0;
}

static bool xh_expand_cmd(const char *tpl, const char *display_num,
                          const char *display_name, int w, int h,
                          char *out, size_t cap)
{
    if (!tpl || !out || cap == 0) return false;
    size_t used = 0;
    for (const char *p = tpl; *p;) {
        const char *token = NULL;
        char tmp[32];
        if (strncmp(p, "{display}", 9) == 0) {
            token = display_num;
            p += 9;
        } else if (strncmp(p, "{screen}", 8) == 0) {
            token = display_name;
            p += 8;
        } else if (strncmp(p, "{width}", 7) == 0) {
            snprintf(tmp, sizeof(tmp), "%d", w);
            token = tmp;
            p += 7;
        } else if (strncmp(p, "{height}", 8) == 0) {
            snprintf(tmp, sizeof(tmp), "%d", h);
            token = tmp;
            p += 8;
        } else {
            if (used + 1 >= cap) return false;
            out[used++] = *p++;
            continue;
        }
        size_t n = strlen(token);
        if (used + n >= cap) return false;
        memcpy(out + used, token, n);
        used += n;
    }
    out[used] = '\0';
    return true;
}

static void xh_parse_display(const char *name, char *display_name, size_t name_cap,
                             char *display_num, size_t num_cap)
{
    if (!name || !name[0]) name = ":1";
    snprintf(display_name, name_cap, "%s", name);
    const char *p = name;
    if (*p == ':') p++;
    size_t n = 0;
    while (*p && *p != '.' && n + 1 < num_cap) {
        display_num[n++] = *p++;
    }
    display_num[n] = '\0';
    if (n == 0) snprintf(display_num, num_cap, "1");
}

static bool xh_display_in_use(const char *display_name)
{
    Display *probe = XOpenDisplay(display_name);
    if (!probe) return false;
    XCloseDisplay(probe);
    return true;
}

static void xh_handle_event(thyme_xhandoff_t *xh, XEvent *ev)
{
    if (getenv("THYMEWM_HANDOFF_DEBUG")) fprintf(stderr, "xh: event type %d\n", ev->type);
    switch (ev->type) {
    case MapRequest: {
        Window w = ev->xmaprequest.window;
        XWindowAttributes wa;
        if (!XGetWindowAttributes(xh->dpy, w, &wa)) break;
        if (wa.override_redirect) {
            XMapWindow(xh->dpy, w);
            break;
        }
        XSelectInput(xh->dpy, w, StructureNotifyMask | PropertyChangeMask |
                                    FocusChangeMask | ExposureMask);
        XSetWindowBorderWidth(xh->dpy, w, 0);
        XMoveResizeWindow(xh->dpy, w, 0, 0, (unsigned)xh->width,
                          (unsigned)xh->height);
        XMapWindow(xh->dpy, w);
        XRaiseWindow(xh->dpy, w);
        XSetInputFocus(xh->dpy, w, RevertToParent, CurrentTime);
        xh->client = w;
        xh->last_capture_ms = 0;
        break;
    }
    case ConfigureRequest: {
        XConfigureRequestEvent *ce = &ev->xconfigurerequest;
        XWindowChanges wc;
        memset(&wc, 0, sizeof(wc));
        unsigned mask = 0;
        XWindowAttributes cwa;
        bool override = XGetWindowAttributes(xh->dpy, ce->window, &cwa) &&
                        cwa.override_redirect;
        if (!override) {
            wc.x = 0;
            wc.y = 0;
            wc.width = xh->width;
            wc.height = xh->height;
            wc.border_width = 0;
            wc.sibling = ce->above;
            wc.stack_mode = ce->detail;
            mask = CWX | CWY | CWWidth | CWHeight | CWBorderWidth |
                   (ce->above ? CWSibling : 0) |
                   (ce->detail ? CWStackMode : 0);
        } else {
            wc.x = ce->x;
            wc.y = ce->y;
            wc.width = ce->width;
            wc.height = ce->height;
            wc.border_width = ce->border_width;
            wc.sibling = ce->above;
            wc.stack_mode = ce->detail;
            mask = ce->value_mask;
        }
        if (mask) XConfigureWindow(xh->dpy, ce->window, mask, &wc);
        break;
    }
    case DestroyNotify:
        if (ev->xdestroywindow.window == xh->client) xh->client = 0;
        break;
    case UnmapNotify:
        if (ev->xunmap.window == xh->client && ev->xunmap.event == xh->client) {
            xh->client = 0;
        }
        break;
    case MapNotify: {
        if (ev->xmap.window == xh->client) {
            XSetInputFocus(xh->dpy, xh->client, RevertToParent, CurrentTime);
            xh->last_capture_ms = 0;
        }
        break;
    }
    default:
        break;
    }
}

static void xh_drain_events(thyme_xhandoff_t *xh)
{
    if (!xh || !xh->dpy) return;
    while (XPending(xh->dpy) > 0) {
        XEvent ev;
        XNextEvent(xh->dpy, &ev);
        xh_handle_event(xh, &ev);
    }
}

static void xh_put565(uint8_t *dst, uint32_t r5, uint32_t g6, uint32_t b5)
{
    uint16_t v = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
    dst[0] = (uint8_t)(v & 0xff);
    dst[1] = (uint8_t)(v >> 8);
}

static void xh_convert_image(const XImage *img, int w, int h, uint8_t *out)
{
    if (!img || !out) return;
    if (img->bits_per_pixel == 16 && img->byte_order == LSBFirst &&
        img->red_mask == 0xf800 && img->green_mask == 0x07e0 &&
        img->blue_mask == 0x001f) {
        for (int y = 0; y < h; y++) {
            const uint8_t *src = (const uint8_t *)img->data +
                                 (size_t)y * (size_t)img->bytes_per_line;
            memcpy(out + (size_t)y * (size_t)w * 2U, src, (size_t)w * 2U);
        }
        return;
    }

    unsigned rm = (unsigned)img->red_mask;
    unsigned gm = (unsigned)img->green_mask;
    unsigned bm = (unsigned)img->blue_mask;
    unsigned rs = 0, gs = 0, bs = 0;
    while (rm && !(rm & 1U)) { rm >>= 1; rs++; }
    while (gm && !(gm & 1U)) { gm >>= 1; gs++; }
    while (bm && !(bm & 1U)) { bm >>= 1; bs++; }
    unsigned rmax = rm ? rm : 1U;
    unsigned gmax = gm ? gm : 1U;
    unsigned bmax = bm ? bm : 1U;
    bool lsb = img->byte_order == LSBFirst;

    for (int y = 0; y < h; y++) {
        uint8_t *dst = out + (size_t)y * (size_t)w * 2U;
        for (int x = 0; x < w; x++) {
            unsigned long p = 0;
            if (img->bits_per_pixel == 32) {
                const uint8_t *q = (const uint8_t *)img->data +
                                   (size_t)y * (size_t)img->bytes_per_line +
                                   (size_t)x * 4U;
                if (lsb) {
                    p = (unsigned long)q[0] | ((unsigned long)q[1] << 8) |
                        ((unsigned long)q[2] << 16) | ((unsigned long)q[3] << 24);
                } else {
                    p = (unsigned long)q[3] | ((unsigned long)q[2] << 8) |
                        ((unsigned long)q[1] << 16) | ((unsigned long)q[0] << 24);
                }
            } else if (img->bits_per_pixel == 24) {
                const uint8_t *q = (const uint8_t *)img->data +
                                   (size_t)y * (size_t)img->bytes_per_line +
                                   (size_t)x * 3U;
                p = lsb ? ((unsigned long)q[0] | ((unsigned long)q[1] << 8) |
                           ((unsigned long)q[2] << 16))
                        : ((unsigned long)q[2] | ((unsigned long)q[1] << 8) |
                           ((unsigned long)q[0] << 16));
            } else if (img->bits_per_pixel == 16) {
                const uint8_t *q = (const uint8_t *)img->data +
                                   (size_t)y * (size_t)img->bytes_per_line +
                                   (size_t)x * 2U;
                p = lsb ? ((unsigned long)q[0] | ((unsigned long)q[1] << 8))
                        : ((unsigned long)q[1] | ((unsigned long)q[0] << 8));
            } else {
                p = XGetPixel((XImage *)img, x, y);
            }
            uint32_t r5 = (uint32_t)((((p >> rs) & rmax) * 31U) / rmax);
            uint32_t g6 = (uint32_t)((((p >> gs) & gmax) * 63U) / gmax);
            uint32_t b5 = (uint32_t)((((p >> bs) & bmax) * 31U) / bmax);
            xh_put565(dst + (size_t)x * 2U, r5, g6, b5);
        }
    }
}

static uint32_t xh_hash(const uint8_t *data, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void xh_capture(thyme_xhandoff_t *xh, uint8_t *out, bool *changed)
{
    *changed = false;
    if (!xh || !out) return;
    if (!xh->client) {
        if (xh->first_capture) {
            memset(out, 0, (size_t)xh->width * (size_t)xh->height * 2U);
            xh->first_capture = false;
            xh->last_hash = 0;
            *changed = true;
        }
        return;
    }
    XImage *img = XGetImage(xh->dpy, xh->root, 0, 0,
                            (unsigned)xh->width, (unsigned)xh->height,
                            AllPlanes, ZPixmap);
    if (!img) return;
    xh_convert_image(img, xh->width, xh->height, out);
    XDestroyImage(img);
    uint32_t h = xh_hash(out, (size_t)xh->width * (size_t)xh->height * 2U);
    if (xh->first_capture || h != xh->last_hash) {
        xh->first_capture = false;
        xh->last_hash = h;
        *changed = true;
    }
}

static void xh_fake_input(thyme_xhandoff_t *xh, uint8_t type, uint8_t detail,
                          int x, int y);

static bool xh_direct_push(thyme_xhandoff_t *xh, uint32_t type,
                           int x, int y, int key, int down)
{
    if (!xh || !xh->direct || !xh->direct_hdr) return false;
    thyme_surf_header_t *h = xh->direct_hdr;
    uint32_t head = h->in_head;
    uint32_t tail = h->in_tail;
    if (head - tail >= THYME_SURFACE_RING) return false;
    thyme_surf_event_t *ev = &h->in_ring[head % THYME_SURFACE_RING];
    ev->type = type;
    ev->x = x;
    ev->y = y;
    ev->key = key;
    ev->down = down;
    __sync_synchronize();
    h->in_head = head + 1;
    __sync_synchronize();
    return true;
}

uint8_t *thyme_xhandoff_direct_pixels(thyme_xhandoff_t *xh)
{
    if (!xh || !xh->direct || !xh->direct_map) return NULL;
    return xh->direct_map + THYME_SURFACE_PIXELS_OFFSET;
}

bool thyme_xhandoff_keyboard_wanted(const thyme_xhandoff_t *xh, bool *wanted)
{
    if (!xh || !xh->direct || !xh->direct_hdr) return false;
    __sync_synchronize();
    if (wanted) *wanted = xh->direct_hdr->kb_wanted != 0;
    return true;
}

bool thyme_xhandoff_take_keyboard_request(thyme_xhandoff_t *xh, bool *wanted)
{
    if (!xh || !xh->direct || !xh->direct_hdr) return false;
    thyme_surf_header_t *h = xh->direct_hdr;
    uint32_t seq = h->kb_seq;
    if (seq == xh->direct_last_kb_seq) return false;
    xh->direct_last_kb_seq = seq;
    if (wanted) *wanted = h->kb_wanted != 0;
    return true;
}

void thyme_xhandoff_app_menu(thyme_xhandoff_t *xh)
{
    if (!xh || !xh->running) return;
    if (xh->direct) {
        xh_direct_push(xh, THYME_SURF_EV_KEY_DOWN, 0, 0, 139, 1);
        xh_direct_push(xh, THYME_SURF_EV_KEY_UP, 0, 0, 139, 0);
        return;
    }
    if (!xh->dpy) return;
    KeyCode kc = XKeysymToKeycode(xh->dpy, XK_Menu);
    if (!kc) return;
    xh_fake_input(xh, XCB_KEY_PRESS, (uint8_t)kc, 0, 0);
    xh_fake_input(xh, XCB_KEY_RELEASE, (uint8_t)kc, 0, 0);
}

thyme_xhandoff_t *thyme_xhandoff_start(const thyme_xhandoff_config_t *cfg,
                                       char *err, size_t err_size)
{
    if (!cfg || !cfg->app || cfg->width < 1 || cfg->height < 1) {
        xh_fail(err, err_size, "invalid handoff configuration");
        return NULL;
    }
    thyme_xhandoff_t *xh = calloc(1, sizeof(*xh));
    if (!xh) {
        xh_fail(err, err_size, "out of memory");
        return NULL;
    }
    xh->width = cfg->width;
    xh->height = cfg->height;
    xh_parse_display(cfg->display_name, xh->display_name, sizeof(xh->display_name),
                     xh->display_num, sizeof(xh->display_num));

    if (cfg->direct) {
        static unsigned direct_seq;
        snprintf(xh->direct_path, sizeof(xh->direct_path),
                 "/tmp/thymewm-surface-%d-%u.shm", (int)getpid(), ++direct_seq);
        xh->direct = true;
        xh->direct_size = THYME_SURFACE_PIXELS_OFFSET +
                          (size_t)xh->width * (size_t)xh->height * 2U;
        xh->direct_fd = open(xh->direct_path, O_CREAT | O_RDWR | O_TRUNC, 0600);
        if (xh->direct_fd < 0 ||
            ftruncate(xh->direct_fd, (off_t)xh->direct_size) != 0) {
            xh_fail(err, err_size, "cannot create direct surface: %s", strerror(errno));
            if (xh->direct_fd >= 0) close(xh->direct_fd);
            unlink(xh->direct_path);
            free(xh);
            return NULL;
        }
        xh->direct_map = mmap(NULL, xh->direct_size, PROT_READ | PROT_WRITE,
                              MAP_SHARED, xh->direct_fd, 0);
        if (xh->direct_map == MAP_FAILED) {
            xh_fail(err, err_size, "cannot mmap direct surface: %s", strerror(errno));
            close(xh->direct_fd);
            unlink(xh->direct_path);
            free(xh);
            return NULL;
        }
        memset(xh->direct_map, 0, xh->direct_size);
        xh->direct_hdr = (thyme_surf_header_t *)xh->direct_map;
        xh->direct_hdr->magic = THYME_SURFACE_MAGIC;
        xh->direct_hdr->version = THYME_SURFACE_VERSION;
        xh->direct_hdr->width = (uint32_t)xh->width;
        xh->direct_hdr->height = (uint32_t)xh->height;
        xh->direct_hdr->stride = (uint32_t)(xh->width * 2);
        xh->direct_hdr->format = THYME_SURFACE_FORMAT_RGB565;
        __sync_synchronize();
        xh->app_pid = xh_spawn_app(cfg->app, NULL, xh->direct_path,
                                   xh->width, xh->height,
                                   cfg->screen_width, cfg->screen_height);
        xh->direct_hdr->owner_pid = (uint32_t)xh->app_pid;
        if (xh->app_pid < 0) {
            xh_fail(err, err_size, "cannot fork app '%s': %s",
                    cfg->app->name, strerror(errno));
            munmap(xh->direct_map, xh->direct_size);
            close(xh->direct_fd);
            unlink(xh->direct_path);
            free(xh);
            return NULL;
        }
        xh->running = true;
        THYME_LOG_INFO("direct: launched '%s' surface %dx%d %s",
                       cfg->app->name, xh->width, xh->height, xh->direct_path);
        return xh;
    }

    if (xh_display_in_use(xh->display_name)) {
        xh_fail(err, err_size, "X display %s is already active", xh->display_name);
        free(xh);
        return NULL;
    }

    char cmd[1024];
    const char *tpl = cfg->server_cmd && cfg->server_cmd[0]
                          ? cfg->server_cmd
                          : XH_DEFAULT_SERVER_CMD;
    if (!xh_expand_cmd(tpl, xh->display_num, xh->display_name,
                       xh->width, xh->height, cmd, sizeof(cmd))) {
        xh_fail(err, err_size, "X server command is too long");
        free(xh);
        return NULL;
    }
    THYME_LOG_INFO("handoff: starting X server for %dx%d on %s: %s",
                   xh->width, xh->height, xh->display_name, cmd);
    xh->server_pid = xh_spawn_shell(cmd, NULL);
    if (xh->server_pid < 0) {
        xh_fail(err, err_size, "cannot fork X server: %s", strerror(errno));
        free(xh);
        return NULL;
    }

    int timeout = cfg->startup_timeout_ms > 0 ? cfg->startup_timeout_ms : 20000;
    uint64_t deadline = xh_now_ms() + (uint64_t)timeout;
    for (;;) {
        bool server_gone = false;
        if (xh_child_exit(&xh->server_pid, &server_gone) || server_gone) {
            xh_fail(err, err_size, "X server exited before opening %s",
                    xh->display_name);
            free(xh);
            return NULL;
        }
        xh->dpy = XOpenDisplay(xh->display_name);
        if (xh->dpy) break;
        if (xh_now_ms() >= deadline) {
            xh_fail(err, err_size, "timed out waiting for X display %s",
                    xh->display_name);
            xh_kill_group(&xh->server_pid, true);
            free(xh);
            return NULL;
        }
        usleep(50000);
    }

    XSetErrorHandler(xh_x_error);
    int screen = DefaultScreen(xh->dpy);
    xh->root = RootWindow(xh->dpy, screen);
    XSelectInput(xh->dpy, xh->root,
                 SubstructureRedirectMask | SubstructureNotifyMask |
                 PropertyChangeMask | StructureNotifyMask);
    xh->wm_protocols = XInternAtom(xh->dpy, "WM_PROTOCOLS", False);
    xh->wm_delete_window = XInternAtom(xh->dpy, "WM_DELETE_WINDOW", False);
    XSync(xh->dpy, False);

    int xscreen = 0;
    xh->xcb = xcb_connect(xh->display_name, &xscreen);
    if (!xh->xcb || xcb_connection_has_error(xh->xcb)) {
        xh_fail(err, err_size, "cannot connect xcb input channel to %s",
                xh->display_name);
        if (xh->xcb) xcb_disconnect(xh->xcb);
        xh->xcb = NULL;
        if (xh->dpy) XCloseDisplay(xh->dpy);
        xh->dpy = NULL;
        xh_kill_group(&xh->server_pid, true);
        free(xh);
        return NULL;
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(xh->xcb));
    xcb_screen_t *xs = it.data;
    xh->xroot = xs ? xs->root : 0;

    xh_apply_target_keymap(xh);
    xh->app_pid = xh_spawn_app(cfg->app, xh->display_name, NULL, 0, 0, 0, 0);
    if (xh->app_pid < 0) {
        xh_fail(err, err_size, "cannot fork app '%s': %s",
                cfg->app->name, strerror(errno));
        if (xh->xcb) xcb_disconnect(xh->xcb);
        if (xh->dpy) XCloseDisplay(xh->dpy);
        xh_kill_group(&xh->server_pid, true);
        free(xh);
        return NULL;
    }

    xh->running = true;
    xh->first_capture = true;
    THYME_LOG_INFO("handoff: launched '%s' on %s (%dx%d)",
                   cfg->app->name, xh->display_name, xh->width, xh->height);
    return xh;
}

bool thyme_xhandoff_running(const thyme_xhandoff_t *xh)
{
    return xh && xh->running;
}

bool thyme_xhandoff_tick(thyme_xhandoff_t *xh, uint8_t *rgb565_out, bool *changed)
{
    if (changed) *changed = false;
    if (!xh || !xh->running) return false;

    if (xh->direct) {
        if (xh_child_exit(&xh->app_pid, &xh->app_exited))
            xh->app_exited = true;
        if (xh->app_exited) {
            xh->running = false;
            return false;
        }
        if (xh->direct_hdr) {
            __sync_synchronize();
            uint32_t seq = xh->direct_hdr->frame_seq;
            if (seq != xh->direct_last_frame) {
                xh->direct_last_frame = seq;
                if (changed) *changed = true;
            }
        }
        return xh->running;
    }
    if (!xh->app_exited) {
        if (xh_child_exit(&xh->app_pid, &xh->app_exited)) {
            xh->app_exited = true;
        }
    }
    if (!xh->server_exited) {
        if (xh_child_exit(&xh->server_pid, &xh->server_exited)) {
            xh->server_exited = true;
        }
    }
    xh_drain_events(xh);

    if (xh->app_exited || xh->server_exited) {
        xh->running = false;
        /* One last drain in case the app mapped and painted before exiting. */
        return false;
    }

    uint64_t now = xh_now_ms();
    if (now >= xh->last_capture_ms &&
        (xh->first_capture || now - xh->last_capture_ms >= XH_CAPTURE_INTERVAL_MS)) {
        xh->last_capture_ms = now;
        if (rgb565_out) xh_capture(xh, rgb565_out, changed);
    }
    return xh->running;
}

static void xh_fake_input(thyme_xhandoff_t *xh, uint8_t type, uint8_t detail,
                          int x, int y)
{
    if (!xh || !xh->xcb || !xh->xroot) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= xh->width) x = xh->width - 1;
    if (y >= xh->height) y = xh->height - 1;
    xcb_test_fake_input(xh->xcb, type, detail, XCB_CURRENT_TIME, xh->xroot,
                        (int16_t)x, (int16_t)y, 0);
    xcb_flush(xh->xcb);
}

void thyme_xhandoff_pointer(thyme_xhandoff_t *xh, int x, int y, bool down)
{
    if (!xh || !xh->running) return;
    bool moved = !xh->last_ptr_valid || x != xh->last_ptr_x ||
                 y != xh->last_ptr_y;
    bool pressed_changed = !xh->last_ptr_valid || down != xh->last_ptr_down;
    if (!moved && !pressed_changed) return;
    if (xh->direct) {
        if (moved) {
            xh_direct_push(xh, THYME_SURF_EV_PTR_MOVE, x, y, 0, down ? 1 : 0);
            xh->last_ptr_x = x;
            xh->last_ptr_y = y;
        }
        if (pressed_changed) {
            xh_direct_push(xh, down ? THYME_SURF_EV_PTR_DOWN : THYME_SURF_EV_PTR_UP,
                           x, y, 0, down ? 1 : 0);
            xh->last_ptr_down = down;
        }
        xh->last_ptr_valid = true;
        return;
    }
    if (moved) {
        xh_fake_input(xh, XCB_MOTION_NOTIFY, 0, x, y);
        xh->last_ptr_x = x;
        xh->last_ptr_y = y;
    }
    if (pressed_changed) {
        xh_fake_input(xh, down ? XCB_BUTTON_PRESS : XCB_BUTTON_RELEASE,
                      1, x, y);
        xh->last_ptr_down = down;
    }
    xh->last_ptr_valid = true;
}

void thyme_xhandoff_key(thyme_xhandoff_t *xh, int linux_code, bool down)
{
    if (!xh || !xh->running || linux_code <= 0) return;
    if (xh->direct) {
        xh_direct_push(xh, down ? THYME_SURF_EV_KEY_DOWN : THYME_SURF_EV_KEY_UP,
                       0, 0, linux_code, down ? 1 : 0);
        return;
    }
    int xcode = linux_code + 8;
    if (xcode < 8 || xcode > 255) return;
    xh_fake_input(xh, down ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                  (uint8_t)xcode, 0, 0);
}

static void xh_fake_keysym(thyme_xhandoff_t *xh, KeySym ks, bool down)
{
    if (!xh || !xh->dpy || !xh->running) return;
    KeyCode kc = XKeysymToKeycode(xh->dpy, ks);
    if (!kc) return;
    xh_fake_input(xh, down ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                  (uint8_t)kc, 0, 0);
}

void thyme_xhandoff_text(thyme_xhandoff_t *xh, const char *text)
{
    static const char shifted_chars[] = "~!@#$%^&*()_+{}|:\"<>?";
    static const char base_chars[] = "`1234567890-=[]\\;',./";
    KeyCode shift_kc;

    if (!xh || !xh->running || !text) return;
    if (xh->direct) {
        for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
            if (*p == '\n' || *p == '\r') {
                xh_direct_push(xh, THYME_SURF_EV_KEY_DOWN, 0, 0, 28, 1);
                xh_direct_push(xh, THYME_SURF_EV_KEY_UP, 0, 0, 28, 0);
            } else if (*p >= 0x20 && *p <= 0x7e) {
                xh_direct_push(xh, THYME_SURF_EV_KEY_CHAR, 0, 0, (int)*p, 1);
            }
        }
        return;
    }
    if (!xh->dpy) return;
    shift_kc = XKeysymToKeycode(xh->dpy, XK_Shift_L);
    while (*text) {
        unsigned char c = (unsigned char)*text++;
        unsigned char base = c;
        bool shift = false;
        if (c == '\n' || c == '\r') {
            xh_fake_keysym(xh, XK_Return, true);
            xh_fake_keysym(xh, XK_Return, false);
            continue;
        }
        if (c < 0x20 || c > 0x7e) continue;
        if (c >= 'A' && c <= 'Z') {
            base = (unsigned char)(c - 'A' + 'a');
            shift = true;
        } else {
            const char *p = strchr(shifted_chars, (int)c);
            if (p != NULL) {
                base = (unsigned char)base_chars[p - shifted_chars];
                shift = true;
            }
        }
        if (shift && shift_kc)
            xh_fake_input(xh, XCB_KEY_PRESS, (uint8_t)shift_kc, 0, 0);
        xh_fake_keysym(xh, (KeySym)base, true);
        xh_fake_keysym(xh, (KeySym)base, false);
        if (shift && shift_kc)
            xh_fake_input(xh, XCB_KEY_RELEASE, (uint8_t)shift_kc, 0, 0);
    }
}

void thyme_xhandoff_request_close(thyme_xhandoff_t *xh)
{
    if (!xh) return;
    if (xh->direct) {
        if (xh->direct_hdr) {
            xh->direct_hdr->close_request = 1;
            __sync_synchronize();
        }
        return;
    }
    if (!xh->dpy || !xh->client) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = xh->client;
    ev.xclient.message_type = xh->wm_protocols;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)xh->wm_delete_window;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(xh->dpy, xh->client, False, NoEventMask, &ev);
    XFlush(xh->dpy);
}

void thyme_xhandoff_destroy(thyme_xhandoff_t *xh)
{
    if (!xh) return;
    xh->running = false;
    if (xh->direct) {
        thyme_xhandoff_request_close(xh);
    } else if (xh->dpy) {
        thyme_xhandoff_request_close(xh);
        XSync(xh->dpy, False);
    }
    if (xh->app_pid > 0) {
        for (int i = 0; i < 40; i++) {
            if (xh_child_exit(&xh->app_pid, &xh->app_exited)) break;
            usleep(10000);
        }
    }
    xh_kill_group(&xh->app_pid, true);
    if (xh->direct_map && xh->direct_map != MAP_FAILED)
        munmap(xh->direct_map, xh->direct_size);
    if (xh->direct_fd > 0) close(xh->direct_fd);
    if (xh->direct_path[0]) unlink(xh->direct_path);
    if (xh->xcb) {
        xcb_disconnect(xh->xcb);
        xh->xcb = NULL;
    }
    if (xh->dpy) {
        XCloseDisplay(xh->dpy);
        xh->dpy = NULL;
    }
    xh_kill_group(&xh->server_pid, true);
    if (xh->display_num[0]) {
        char path[128];
        snprintf(path, sizeof(path), "/tmp/.X11-unix/X%s", xh->display_num);
        unlink(path);
        snprintf(path, sizeof(path), "/tmp/.X%s-lock", xh->display_num);
        unlink(path);
    }
    free(xh);
}
