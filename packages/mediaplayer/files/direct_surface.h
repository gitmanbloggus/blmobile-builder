#ifndef THYME_DIRECT_SURFACE_H
#define THYME_DIRECT_SURFACE_H

#include <stdint.h>

#define THYME_SURFACE_MAGIC 0x54485331u /* THS1 */
#define THYME_SURFACE_VERSION 1u
#define THYME_SURFACE_PIXELS_OFFSET 4096u
#define THYME_SURFACE_FORMAT_RGB565 1u
#define THYME_SURFACE_RING 128u

enum {
    THYME_SURF_EV_PTR_DOWN = 1,
    THYME_SURF_EV_PTR_UP = 2,
    THYME_SURF_EV_PTR_MOVE = 3,
    THYME_SURF_EV_KEY_DOWN = 4,
    THYME_SURF_EV_KEY_UP = 5,
    THYME_SURF_EV_KEY_CHAR = 6
};

typedef struct {
    uint32_t type;
    int32_t x;
    int32_t y;
    int32_t key;
    int32_t down;
} thyme_surf_event_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    volatile uint32_t frame_seq;
    volatile uint32_t close_request;
    volatile uint32_t kb_wanted;
    volatile uint32_t kb_seq;
    volatile uint32_t in_head;
    volatile uint32_t in_tail;
    thyme_surf_event_t in_ring[THYME_SURFACE_RING];
    volatile uint32_t owner_pid;
} thyme_surf_header_t;

#endif
