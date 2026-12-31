#ifndef THYME_MEDIA_OVERLAY_H
#define THYME_MEDIA_OVERLAY_H

#include <stdbool.h>
#include <stdint.h>

typedef struct thyme_media_overlay thyme_media_overlay_t;

thyme_media_overlay_t *thyme_media_overlay_create(void);
void thyme_media_overlay_destroy(thyme_media_overlay_t *ov);

/* Scan /tmp for a new fullscreen media overlay shared surface. */
bool thyme_media_overlay_try_open(thyme_media_overlay_t *ov);
/* Returns false if the surface asked to close or its owner exited. */
bool thyme_media_overlay_alive(thyme_media_overlay_t *ov);
bool thyme_media_overlay_active(const thyme_media_overlay_t *ov);
void thyme_media_overlay_close(thyme_media_overlay_t *ov);

uint8_t *thyme_media_overlay_pixels(thyme_media_overlay_t *ov);
int thyme_media_overlay_width(const thyme_media_overlay_t *ov);
int thyme_media_overlay_height(const thyme_media_overlay_t *ov);
uint32_t thyme_media_overlay_frame_seq(const thyme_media_overlay_t *ov);

void thyme_media_overlay_pointer(thyme_media_overlay_t *ov, int x, int y, bool down);
void thyme_media_overlay_key(thyme_media_overlay_t *ov, int linux_code, bool down);
void thyme_media_overlay_request_close(thyme_media_overlay_t *ov);

#endif /* THYME_MEDIA_OVERLAY_H */
