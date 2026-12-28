/* bl-init: minimal PID 1 for Balloon Linux Mobile.
 * Mounts proc/sys/dev, sets hostname, runs /etc/rc.local, then keeps a
 * root shell on /dev/console respawned forever. Static, -Os, no deps.
 * /bin/sh comes from the busybox package (see ../../busybox/PKG.yml).
 */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>

static int have_devtmpfs;	/* the kernel populates /dev itself */

static void domount(const char *src, const char *tgt, const char *fs,
		    unsigned long flags, const char *data)
{
	if (mount(src, tgt, fs, flags, data) == 0) {
		if (strcmp(fs, "devtmpfs") == 0)
			have_devtmpfs = 1;
	} else {
		/* devtmpfs may be missing on NOMMU/2.4 trees; try tmpfs. Only
		 * then: over a working devtmpfs (any other error) it would hide
		 * the kernel's nodes. */
		if (strcmp(fs, "devtmpfs") == 0 && errno == ENODEV)
			mount("none", tgt, "tmpfs", flags, "mode=0755");
	}
}

static void consolesetup(void)
{
	int fd = open("/dev/console", O_RDWR);
	if (fd < 0)
		return;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2)
		close(fd);
}

int main(void)
{
	FILE *f;
	char host[64];
	pid_t pid;
	int st;

	if (getpid() != 1) {
		fprintf(stderr, "bl-init: only useful as PID 1\n");
		return 1;
	}
	signal(SIGCHLD, SIG_DFL);

	/* PID1 inherits the kernel's near-empty environment; hooks and
	 * system() calls need a usable PATH (this was silently breaking
	 * rc.local.d hooks: `loadkmap: not found`). */
	setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);

	/* nosuid/noexec/nodev are mount flags, not filesystem options:
	 * passed as data, newer kernels (7.x) refuse the mount ("Unknown
	 * parameter 'nosuid'"), which left /dev/pts empty (no ptys for
	 * dropbear) and put a tmpfs over /dev. */
	domount("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
	domount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
	domount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
	mkdir("/dev/pts", 0755);
	domount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "mode=0620,gid=5");
	/* Writable scratch: root arrives read-only (kernel default and our
	 * initramfs both mount ro); hooks and status files need /tmp. */
	domount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	mount("/", "/", 0, MS_REMOUNT, 0);
	/* Loopback is declared in /etc/network/interfaces but nothing runs
	 * ifup: bring it here so TCP-to-self (X over 127.0.0.1, local IPC)
	 * works from first boot. */
	system("ip link set lo up >/dev/null 2>&1; ip addr add 127.0.0.1/8 dev lo >/dev/null 2>&1");

	f = fopen("/etc/hostname", "r");
	if (f) {
		if (fgets(host, sizeof host, f)) {
			host[strcspn(host, "\r\n")] = 0;
			if (*host)
				sethostname(host, strlen(host));
		}
		fclose(f);
	}
	if (!have_devtmpfs) {
		/* an initramfs may have moved its devtmpfs here already
		 * (then our own mount above fails): that counts too */
		char l[256];
		f = fopen("/proc/mounts", "r");
		while (f && fgets(l, sizeof l, f))
			if (strstr(l, " /dev devtmpfs "))
				have_devtmpfs = 1;
		if (f)
			fclose(f);
	}
	if (have_devtmpfs)
		goto dev_done;
	if (access("/dev/console", F_OK) != 0) {
		/* No devtmpfs (pre-2.6.32 kernels, e.g. trout): /dev is an
		 * empty tmpfs, so populate it via busybox mdev. */
		system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	}
	/* No devtmpfs: mdev is unreliable here, so every node that matters
	 * is created statically below (plus an mdev pass for anything
	 * dynamic). With devtmpfs (mainline) the kernel's nodes are right
	 * and this table would replace them with wrong ones. */
	system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	{
		static const struct { const char *n; int blk; mode_t m; int ma, mi; } t[] = {
			/* mem/misc */
			{ "mem", 0, 0640, 1, 1 }, { "kmem", 0, 0640, 1, 2 },
			{ "null", 0, 0666, 1, 3 }, { "port", 0, 0640, 1, 4 },
			{ "zero", 0, 0666, 1, 5 }, { "full", 0, 0666, 1, 7 },
			{ "random", 0, 0666, 1, 8 }, { "urandom", 0, 0666, 1, 9 },
			{ "kmsg", 0, 0644, 1, 11 },
			/* pty / console / VTs */
			{ "ptmx", 0, 0666, 5, 2 }, { "tty", 0, 0666, 5, 0 },
			{ "console", 0, 0600, 5, 1 },
			{ "mice", 0, 0644, 10, 63 }, { "fuse", 0, 0666, 10, 229 },
			/* framebuffer */
			{ "fb0", 0, 0660, 29, 0 },
			/* SD/MMC (keep root + siblings present even if mdev sulks) */
			{ "mmcblk0", 1, 0660, 179, 0 }, { "mmcblk0p1", 1, 0660, 179, 1 },
			{ "mmcblk0p2", 1, 0660, 179, 2 }, { "mmcblk0p3", 1, 0660, 179, 3 },
		};
		char p[64];
		unsigned i, k;
		mode_t um = umask(0);	/* the table's modes, not 0644 */
		for (i = 0; i < sizeof t / sizeof t[0]; i++) {
			snprintf(p, sizeof p, "/dev/%s", t[i].n);
			/* A stale regular file here (born from a redirect on
			 * an old boot without nodes) would block mknod and
			 * silently eat writes forever: remove first. */
			unlink(p);
			mknod(p, (t[i].blk ? S_IFBLK : S_IFCHR) | t[i].m,
			      makedev(t[i].ma, t[i].mi));
		}
		mkdir("/dev/input", 0755);
		mkdir("/dev/pts", 0755);
		for (k = 0; k < 64; k++) { /* all VTs: X takes a fresh one */
			snprintf(p, sizeof p, "/dev/tty%u", k);
			mknod(p, S_IFCHR | 0620, makedev(4, k));
		}
		for (k = 0; k < 4; k++) { /* serial */
			snprintf(p, sizeof p, "/dev/ttyS%u", k);
			mknod(p, S_IFCHR | 0620, makedev(4, 64 + k));
		}
		for (k = 0; k < 8; k++) { /* loop */
			snprintf(p, sizeof p, "/dev/loop%u", k);
			mknod(p, S_IFBLK | 0660, makedev(7, k));
		}
		for (k = 0; k < 8; k++) { /* input events (trout: 5, minors 64+) */
			snprintf(p, sizeof p, "/dev/input/event%u", k);
			mknod(p, S_IFCHR | 0660, makedev(13, 64 + k));
		}
		umask(um);
	}
dev_done:
	consolesetup();
	printf("\nballoon linux mobile — /etc/rc.local next\n");
	if (access("/etc/rc.local", X_OK) == 0)
		system("/etc/rc.local");

	for (;;) {
		pid = fork();
		if (pid == 0) {
			setsid();
			execl("/bin/sh", "sh", "-l", (char *)0);
			_exit(127);
		}
		if (pid < 0) {
			sleep(5);
			continue;
		}
		while (waitpid(pid, &st, 0) < 0)
			;
		printf("bl-init: shell exited, respawning\n");
		sleep(1);
	}
	return 0;
}
