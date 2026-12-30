/* Bionic -> musl shim for libhgl.so's 73 imports (see HGL_COMPAT_PLAN.md, step 1 audit). */
#include "shim.h"
#include "hw3d_abi.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int hgl_trace;
uintptr_t hgl_blob_base;
/* Offset of the blob instruction that called the shim (for decomp lookup). */
#define CALLER ((unsigned)((uintptr_t)__builtin_return_address(0) - hgl_blob_base))

#define TRACE(...) do { if (hgl_trace) fprintf(stderr, "hgl-trace: " __VA_ARGS__); } while (0)

/* ---- errno / stack protector ---- */
static int *b_errno(void) { return &errno; }

uintptr_t hgl_stack_guard = 0x2f8a6c1du;
static void b_stack_chk_fail(void)
{
	fprintf(stderr, "hgl: stack smashing detected inside libhgl.so\n");
	abort();
}

/* ---- liblog / libcutils ---- */
static int b_android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	static const char lv[] = "??VDIWEFS";
	if (!getenv("HGL_LOG") && prio < 6) /* default: errors and above */
		return 0;
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "%c/%s: ", (prio >= 0 && prio < 9) ? lv[prio] : '?', tag ? tag : "");
	int n = vfprintf(stderr, fmt, ap);
	fputc('\n', stderr);
	va_end(ap);
	return n;
}

#define PROP_VALUE_MAX 92
static int b_property_get(const char *key, char *value, const char *def)
{
	char env[128] = "HGL_PROP_";
	size_t o = strlen(env);
	for (const char *k = key; *k && o < sizeof env - 1; k++)
		env[o++] = (*k == '.') ? '_' : *k;
	env[o] = 0;
	const char *v = getenv(env);
	if (!v)
		v = def ? def : "";
	strncpy(value, v, PROP_VALUE_MAX - 1);
	value[PROP_VALUE_MAX - 1] = 0;
	TRACE("property_get(%s) = \"%s\"\n", key, value);
	return (int)strlen(value);
}

/* ---- pthread mutex: Bionic's is one 32-bit word inside blob structs.
 * The word holds a pointer to a host mutex, allocated lazily.
 * Bionic static initialisers: 0 normal, 0x4000 recursive, 0x8000 errorcheck. */
#define B_MUTEX_RECURSIVE_INIT  0x4000u
#define B_MUTEX_ERRCHECK_INIT   0x8000u

static pthread_mutex_t *mutex_alloc(int type)
{
	pthread_mutex_t *m = malloc(sizeof *m);
	pthread_mutexattr_t a;
	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, type);
	pthread_mutex_init(m, &a);
	pthread_mutexattr_destroy(&a);
	return m;
}

static int is_static_init(uint32_t w)
{
	return w == 0 || w == B_MUTEX_RECURSIVE_INIT || w == B_MUTEX_ERRCHECK_INIT;
}

static pthread_mutex_t *mutex_get(volatile uint32_t *word)
{
	uint32_t w = *word;
	if (!is_static_init(w))
		return (pthread_mutex_t *)w;
	int type = w == B_MUTEX_RECURSIVE_INIT ? PTHREAD_MUTEX_RECURSIVE :
		   w == B_MUTEX_ERRCHECK_INIT ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL;
	pthread_mutex_t *m = mutex_alloc(type);
	if (!__sync_bool_compare_and_swap(word, w, (uint32_t)m)) {
		pthread_mutex_destroy(m);
		free(m);
	}
	return (pthread_mutex_t *)*word;
}

static int b_pthread_mutex_init(volatile uint32_t *word, const long *battr)
{
	/* Bionic mutexattr is a long; type in low bits: 0 normal, 1 recursive, 2 errorcheck */
	int type = PTHREAD_MUTEX_NORMAL;
	if (battr) {
		if ((*battr & 3) == 1) type = PTHREAD_MUTEX_RECURSIVE;
		else if ((*battr & 3) == 2) type = PTHREAD_MUTEX_ERRORCHECK;
	}
	*word = (uint32_t)mutex_alloc(type);
	return 0;
}
static int b_pthread_mutex_lock(volatile uint32_t *w) { return pthread_mutex_lock(mutex_get(w)); }
static int b_pthread_mutex_unlock(volatile uint32_t *w) { return pthread_mutex_unlock(mutex_get(w)); }

static int b_pthread_create(pthread_t *t, const void *battr, void *(*fn)(void *), void *arg)
{
	if (battr)
		TRACE("pthread_create: ignoring Bionic attr %p\n", battr);
	return pthread_create(t, 0, fn, arg);
}

/* ---- ioctl with optional trace ---- */

/* HW3D_WAIT blocks until GPU IRQ 20, which has never been seen firing on this
 * board (GPU_ISSUES §4). Bound it with a one-shot timer (HGL_IRQ_TIMEOUT_MS,
 * default 100) so eglSwapBuffers can't hang; a timeout is reported as success. */
static void alarm_nop(int s) { (void)s; }
unsigned hgl_irq_timeouts, hgl_irq_ok;

static int wait_irq(int fd, unsigned long cmd, void *arg)
{
	static int ms = -1;
	if (ms < 0)
		ms = getenv("HGL_IRQ_TIMEOUT_MS") ? atoi(getenv("HGL_IRQ_TIMEOUT_MS")) : 100;
	struct sigaction sa = { .sa_handler = alarm_nop }, old;   /* no SA_RESTART */
	sigaction(SIGALRM, &sa, &old);
	struct itimerval it = { .it_value = { ms / 1000, (ms % 1000) * 1000 } }, off = { { 0, 0 }, { 0, 0 } };
	setitimer(ITIMER_REAL, &it, 0);
	int r = ioctl(fd, cmd, arg);
	int e = errno;
	setitimer(ITIMER_REAL, &off, 0);
	sigaction(SIGALRM, &old, 0);
	if (r < 0 && e == EINTR) {
		if (hgl_irq_timeouts++ == 0)
			fprintf(stderr, "hgl: HW3D_WAIT timed out after %d ms (no GPU IRQ); continuing\n", ms);
		return 0;
	}
	if (r == 0)
		hgl_irq_ok++;
	errno = e;
	return r;
}

static int b_ioctl(int fd, unsigned long cmd, void *arg)
{
	int r = cmd == HW3D_IOCTL_WAIT ? wait_irq(fd, cmd, arg) : ioctl(fd, cmd, arg);
	if (hgl_trace) {
		const char *n = hw3d_ioctl_name(cmd);
		int e = errno;
		fprintf(stderr, "hgl-trace: [blob+0x%05x] ioctl(fd=%d, %s%s0x%08lx, %p) = %d%s%s\n",
			CALLER, fd,
			n ? n : "", n ? " " : "", cmd, arg, r,
			r < 0 ? " errno=" : "", r < 0 ? strerror(e) : "");
		if (cmd == HW3D_IOCTL_PMEM_GET_PHYS && r == 0 && arg)
			fprintf(stderr, "hgl-trace:   region {offset=0x%08x len=0x%08x}\n",
				((uint32_t *)arg)[0], ((uint32_t *)arg)[1]);
		errno = e;
	}
	return r;
}

static int hw3d_fd = -1;

static int b_open(const char *path, int flags, int mode)
{
	int r = open(path, flags, mode);
	TRACE("open(\"%s\", 0x%x) = %d\n", path, flags, r);
	if (r >= 0 && !strcmp(path, HW3D_DEV_HW3D))
		hw3d_fd = r;
	return r;
}

static void *b_mmap(void *a, size_t len, int prot, int flags, int fd, long off)
{
	void *r;
	/* HGL_FAKE_REGS=1: back the register window with plain RAM holding only
	 * the chip ID, to test whether rendering depends on the real GPU. */
	if (fd == hw3d_fd && len == HW3D_REGS_SIZE && getenv("HGL_FAKE_REGS")) {
		r = mmap(a, len, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (r != MAP_FAILED)
			((uint32_t *)r)[0x10000 / 4] = 0x51301002;
		fprintf(stderr, "hgl: FAKE register window at %p\n", r);
	} else
		r = mmap(a, len, prot, flags, fd, off);
	TRACE("[blob+0x%05x] mmap(len=0x%zx, prot=%d, flags=0x%x, fd=%d, off=0x%lx) = %p\n",
	      CALLER, len, prot, flags, fd, off, r);
	return r;
}

static int b_munmap(void *a, size_t len)
{
	TRACE("[blob+0x%05x] munmap(%p, 0x%zx)\n", CALLER, a, len);
	return munmap(a, len);
}

static int b_close(int fd)
{
	TRACE("[blob+0x%05x] close(%d)\n", CALLER, fd);
	return close(fd);
}

/* ---- sockets: only the qeglTools profiler uses these; keep it off ---- */
static int b_socket(int d, int t, int p)
{
	(void)d; (void)t; (void)p;
	TRACE("socket() refused (profiler disabled)\n");
	errno = EACCES;
	return -1;
}

/* ---- __aeabi helpers ---- */
static void b_aeabi_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }

/* Provided by libgcc; take their addresses. */
#define AEABI(x) extern char x[];
AEABI(__aeabi_cfcmpeq) AEABI(__aeabi_cfcmple) AEABI(__aeabi_cfrcmple)
AEABI(__aeabi_d2iz) AEABI(__aeabi_f2d) AEABI(__aeabi_f2iz) AEABI(__aeabi_fadd)
AEABI(__aeabi_fcmpgt) AEABI(__aeabi_fcmple) AEABI(__aeabi_fdiv) AEABI(__aeabi_fmul)
AEABI(__aeabi_frsub) AEABI(__aeabi_fsub) AEABI(__aeabi_i2f) AEABI(__aeabi_idivmod)
AEABI(__aeabi_ldivmod) AEABI(__aeabi_ui2f) AEABI(__aeabi_uidivmod)
AEABI(__aeabi_unwind_cpp_pr0)

struct shim_ent { const char *name; void *addr; };

#define P(n) { #n, (void *)n }
#define W(n, f) { #n, (void *)f }

static const struct shim_ent table[] = {
	/* Bionic-specific */
	W(__errno, b_errno),
	W(__stack_chk_guard, &hgl_stack_guard),
	W(__stack_chk_fail, b_stack_chk_fail),
	W(__android_log_print, b_android_log_print),
	W(property_get, b_property_get),
	W(pthread_mutex_init, b_pthread_mutex_init),
	W(pthread_mutex_lock, b_pthread_mutex_lock),
	W(pthread_mutex_unlock, b_pthread_mutex_unlock),
	W(pthread_create, b_pthread_create),
	P(pthread_join), P(pthread_self),
	/* traced */
	W(ioctl, b_ioctl), W(open, b_open), W(mmap, b_mmap),
	W(socket, b_socket),
	/* plain libc pass-through */
	W(munmap, b_munmap), W(close, b_close),
	P(abort), P(accept), P(atoi), P(bind), P(clock_gettime),
	P(fclose), P(fcntl), P(fgets), P(floor), P(fopen), P(free), P(fscanf),
	P(getpid), P(gettimeofday), P(inet_addr), P(listen), P(malloc),
	P(memcpy), P(memset), P(puts), P(read), P(realloc),
	P(scalbnf), P(setsockopt), P(sprintf), P(strcmp), P(strcpy), P(strerror),
	P(strlen), P(strncmp), P(strncpy), P(strrchr), P(strtol), P(strtoul),
	P(usleep), P(vsprintf), P(write),
	/* EABI */
	W(__aeabi_memcpy, b_aeabi_memcpy), W(__aeabi_memcpy4, b_aeabi_memcpy),
	P(__aeabi_cfcmpeq), P(__aeabi_cfcmple), P(__aeabi_cfrcmple), P(__aeabi_d2iz),
	P(__aeabi_f2d), P(__aeabi_f2iz), P(__aeabi_fadd), P(__aeabi_fcmpgt),
	P(__aeabi_fcmple), P(__aeabi_fdiv), P(__aeabi_fmul), P(__aeabi_frsub),
	P(__aeabi_fsub), P(__aeabi_i2f), P(__aeabi_idivmod), P(__aeabi_ldivmod),
	P(__aeabi_ui2f), P(__aeabi_uidivmod), P(__aeabi_unwind_cpp_pr0),
};

void *hgl_shim_resolve(const char *name)
{
	for (size_t i = 0; i < sizeof table / sizeof *table; i++)
		if (!strcmp(table[i].name, name))
			return table[i].addr;
	return 0;
}

void hgl_shim_init(void)
{
	hgl_trace = getenv("HGL_TRACE") != 0;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	hgl_stack_guard ^= (uintptr_t)ts.tv_nsec ^ ((uintptr_t)getpid() << 16);
}
