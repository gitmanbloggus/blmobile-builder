#ifndef THYMEWM_ORIENT_H
#define THYMEWM_ORIENT_H

#include <stdbool.h>

/* Orientation sensors read directly through /dev/i2c-0 (loads i2c-dev if
 * needed): Motorola Backflip LIS331DLH @ 0x18, HTC Dream AK8976A @ 0x1C
 * (CPLD power/clock/reset driven via sysfs GPIO before probing). */
typedef struct thyme_orient thyme_orient_t;

thyme_orient_t *thyme_orient_create(void);
void thyme_orient_destroy(thyme_orient_t *o);
/* Board-frame gravity vector (Android-style axes: X right, Y up, Z out of
 * the screen in natural portrait). Returns false if the sensor is absent or
 * a read fails. */
bool thyme_orient_read(thyme_orient_t *o, int *x, int *y, int *z);
/* Classify board-frame gravity into a logical rotation (0/90/180/270).
 * Returns -1 while the phone is lying flat/too ambiguous to tell. */
int thyme_orient_rotation_from_xyz(int x, int y, int z);

#endif
