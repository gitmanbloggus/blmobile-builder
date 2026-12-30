/* acoustic-load: run the stock HTC libhtc_acoustic.so (Donut ROM) on
 * blmobile to upload the codec acoustic tables to the ARM9.
 *
 * libhtc_acoustic's set_acoustic_parameters(void) opens /dev/htc-acoustic
 * (which allocates a 64 KB SMEM table over ONCRPC), parses
 * /system/etc/AudioPara4.csv (or AudioPara_<ro.carrier>.csv) into it via
 * mmap, then issues ACOUSTIC_ARM11_DONE. Without this, the ARM9 has no
 * codec gain tables and the DSP output is silent.
 *
 * Uses hgl's Bionic loader + shim; this file only adds the libc imports the
 * hgl shim table lacks.
 * usage: acoustic-load [path/to/libhtc_acoustic.so]
 * env:   HGL_PROP_ro_carrier=<carrier> to pick AudioPara_<carrier>.csv
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "loader.h"
#include "shim.h"

static void *no_dlopen(const char *f, int m) { (void)m; fprintf(stderr, "acoustic: dlopen(%s) -> NULL (not supported)\n", f); return NULL; }
static void *no_dlsym(void *h, const char *s) { (void)h; (void)s; return NULL; }
static int no_dlclose(void *h) { (void)h; return 0; }
static void *op_new_arr(size_t n) { return malloc(n); }
static void unwind_stub(void) { abort(); }
/* Bionic and musl ARM struct stat both mirror the kernel's stat64 layout
 * (st_size at offset 48), so fstat passes straight through. */
_Static_assert(__builtin_offsetof(struct stat, st_size) == 48, "stat layout");

#define E(n, f) { #n, (void *)(f) }
static const struct { const char *name; void *addr; } extra[] = {
	E(strcpy, strcpy), E(strerror, strerror), E(snprintf, snprintf),
	E(memcpy, memcpy), E(malloc, malloc), E(strtol, strtol),
	E(fstat, fstat), E(read, read), E(strtok, strtok), E(memset, memset),
	E(strcmp, strcmp), E(strchr, strchr), E(free, free),
	E(_Znaj, op_new_arr), E(dlopen, no_dlopen), E(dlsym, no_dlsym),
	E(dlclose, no_dlclose), E(__aeabi_unwind_cpp_pr0, unwind_stub),
	E(__aeabi_unwind_cpp_pr1, unwind_stub),
};

static void *resolve(const char *name)
{
	void *p = hgl_shim_resolve(name);
	size_t i;

	if (p)
		return p;
	for (i = 0; i < sizeof extra / sizeof *extra; i++)
		if (!strcmp(extra[i].name, name))
			return extra[i].addr;
	return NULL;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/system/lib/libhtc_acoustic.so";
	struct hgl_lib *lib;
	int (*set_params)(void);
	int rc;

	hgl_shim_init();
	lib = hgl_load(path, resolve, 0);
	if (!lib) {
		fprintf(stderr, "acoustic: cannot load %s\n", path);
		return 1;
	}
	set_params = (int (*)(void))hgl_sym(lib, "set_acoustic_parameters");
	if (!set_params) {
		fprintf(stderr, "acoustic: no set_acoustic_parameters\n");
		return 1;
	}
	rc = set_params();
	printf("set_acoustic_parameters() = %d\n", rc);
	return rc != 0;
}
