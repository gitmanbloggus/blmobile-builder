#ifndef HGL_SHIM_H
#define HGL_SHIM_H

#include <stdint.h>
extern int hgl_trace;
extern uintptr_t hgl_blob_base;   /* set by the loader; trace prints blob offsets */
void hgl_shim_init(void);           /* reads HGL_TRACE, seeds stack guard */
void *hgl_shim_resolve(const char *name);

#endif
