#ifndef HGL_LOADER_H
#define HGL_LOADER_H

struct hgl_lib;

/* Resolver for undefined symbols. Return 0 if unknown. */
typedef void *(*hgl_resolve_fn)(const char *name);

/* Map, relocate and initialise a Bionic ARM shared object.
 * Unknown imports are reported on stderr; load fails unless allow_missing. */
struct hgl_lib *hgl_load(const char *path, hgl_resolve_fn resolve, int allow_missing);
void *hgl_sym(struct hgl_lib *lib, const char *name);
void *hgl_base(struct hgl_lib *lib);

#endif
