/*
 * Fullscreen shared-memory media surface overlay.
 *
 * External media players launched by an Android app (which itself renders
 * into a direct LVGL texture) create /tmp/thymewm-overlay-*.shm using the
 * same header/ring protocol as direct_surface.h.  ThymeWM watches for such a
 * surface while a direct Android app is active and composites it fullscreen
 * above the app until the player exits or requests close.
 */
#include "media_overlay.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "direct_surface.h"

struct thyme_media_overlay {
    int fd;
    uint8_t *map;
    size_t size;
    thyme_surf_header_t *hdr;
    char path[256];
    int width;
    int height;
    int last_ptr_x, last_ptr_y;
    bool last_ptr_down;
    bool last_ptr_valid;
};

thyme_media_overlay_t *thyme_media_overlay_create(void)
{
    thyme_media_overlay_t *ov = calloc(1, sizeof(*ov));
    if (ov) ov->fd = -1;
    return ov;
}

static void overlay_unmap(thyme_media_overlay_t *ov)
{
    if (!ov) return;
    if (ov->map && ov->map != MAP_FAILED) munmap(ov->map, ov->size);
    ov->map = NULL;
    ov->hdr = NULL;
    ov->size = 0;
    if (ov->fd >= 0) close(ov->fd);
    ov->fd = -1;
    ov->width = ov->height = 0;
    ov->path[0] = '\0';
    ov->last_ptr_valid = false;
    ov->last_ptr_down = false;
}

void thyme_media_overlay_close(thyme_media_overlay_t *ov)
{
    if (!ov) return;
    if (ov->hdr) {
        ov->hdr->close_request = 1;
        __sync_synchronize();
    }
    if (ov->path[0]) unlink(ov->path);
    overlay_unmap(ov);
}

void thyme_media_overlay_destroy(thyme_media_overlay_t *ov)
{
    if (!ov) return;
    thyme_media_overlay_close(ov);
    free(ov);
}

static bool owner_alive(uint32_t pid)
{
    if (pid == 0) return false;
    if (kill((pid_t)pid, 0) == 0) return true;
    return errno != ESRCH;
}

bool thyme_media_overlay_alive(thyme_media_overlay_t *ov)
{
    if (!ov || !ov->hdr) return false;
    __sync_synchronize();
    if (ov->hdr->close_request) return false;
    return owner_alive(ov->hdr->owner_pid);
}

bool thyme_media_overlay_try_open(thyme_media_overlay_t *ov)
{
    if (!ov || ov->hdr) return false;
    DIR *d = opendir("/tmp");
    if (!d) return false;
    struct dirent *de;
    bool found = false;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        if (strncmp(name, "thymewm-overlay-", 16) != 0) continue;
        size_t n = strlen(name);
        if (n < 4 || strcmp(name + n - 4, ".shm") != 0) continue;
        char path[256];
        snprintf(path, sizeof(path), "/tmp/%s", name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (st.st_size < (off_t)THYME_SURFACE_PIXELS_OFFSET) continue;
        int fd = open(path, O_RDWR);
        if (fd < 0) continue;
        uint8_t *map = mmap(NULL, (size_t)st.st_size, PROT_READ | PROT_WRITE,
                            MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) {
            close(fd);
            continue;
        }
        thyme_surf_header_t *h = (thyme_surf_header_t *)map;
        __sync_synchronize();
        bool close_req = h->close_request != 0;
        uint32_t owner = h->owner_pid;
        bool alive = owner_alive(owner);
        bool ok = h->magic == THYME_SURFACE_MAGIC &&
                  h->format == THYME_SURFACE_FORMAT_RGB565 &&
                  h->width > 0 && h->height > 0 &&
                  owner != 0 &&
                  (off_t)st.st_size >=
                      (off_t)(THYME_SURFACE_PIXELS_OFFSET +
                              (uint64_t)h->width * h->height * 2U);
        if (ok && (close_req || !alive)) ok = false;
        if (!ok) {
            munmap(map, (size_t)st.st_size);
            close(fd);
            if (close_req || (owner != 0 && !alive)) unlink(path);
            continue;
        }
        ov->fd = fd;
        ov->map = map;
        ov->size = (size_t)st.st_size;
        ov->hdr = h;
        snprintf(ov->path, sizeof(ov->path), "%s", path);
        ov->width = (int)h->width;
        ov->height = (int)h->height;
        ov->last_ptr_valid = false;
        ov->last_ptr_down = false;
        found = true;
        break;
    }
    closedir(d);
    return found;
}

bool thyme_media_overlay_active(const thyme_media_overlay_t *ov)
{
    return ov && ov->hdr != NULL;
}

uint8_t *thyme_media_overlay_pixels(thyme_media_overlay_t *ov)
{
    if (!ov || !ov->map) return NULL;
    return ov->map + THYME_SURFACE_PIXELS_OFFSET;
}

int thyme_media_overlay_width(const thyme_media_overlay_t *ov)
{
    return ov ? ov->width : 0;
}

int thyme_media_overlay_height(const thyme_media_overlay_t *ov)
{
    return ov ? ov->height : 0;
}

uint32_t thyme_media_overlay_frame_seq(const thyme_media_overlay_t *ov)
{
    if (!ov || !ov->hdr) return 0;
    __sync_synchronize();
    return ov->hdr->frame_seq;
}

static bool overlay_push(thyme_media_overlay_t *ov, uint32_t type,
                         int x, int y, int key, int down)
{
    if (!ov || !ov->hdr) return false;
    thyme_surf_header_t *h = ov->hdr;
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

void thyme_media_overlay_pointer(thyme_media_overlay_t *ov, int x, int y, bool down)
{
    if (!ov || !ov->hdr) return;
    bool moved = !ov->last_ptr_valid || x != ov->last_ptr_x ||
                 y != ov->last_ptr_y;
    bool changed = !ov->last_ptr_valid || down != ov->last_ptr_down;
    if (!moved && !changed) return;
    if (moved) {
        overlay_push(ov, THYME_SURF_EV_PTR_MOVE, x, y, 0, down ? 1 : 0);
        ov->last_ptr_x = x;
        ov->last_ptr_y = y;
    }
    if (changed) {
        overlay_push(ov, down ? THYME_SURF_EV_PTR_DOWN : THYME_SURF_EV_PTR_UP,
                     x, y, 0, down ? 1 : 0);
        ov->last_ptr_down = down;
    }
    ov->last_ptr_valid = true;
}

void thyme_media_overlay_key(thyme_media_overlay_t *ov, int linux_code, bool down)
{
    if (!ov || !ov->hdr || linux_code <= 0) return;
    overlay_push(ov, down ? THYME_SURF_EV_KEY_DOWN : THYME_SURF_EV_KEY_UP,
                 0, 0, linux_code, down ? 1 : 0);
}

void thyme_media_overlay_request_close(thyme_media_overlay_t *ov)
{
    if (!ov || !ov->hdr) return;
    ov->hdr->close_request = 1;
    __sync_synchronize();
}
