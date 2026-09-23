/* bl-init: minimal PID 1 for Balloon Linux Mobile.
 * Mounts proc/sys/dev, sets hostname, runs /etc/rc.local, then keeps a
 * root shell on /dev/console respawned forever. Static, -Os, no deps.
 * /bin/sh comes from the busybox package (see ../../busybox/PKG.yml).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>

static void domount(const char *src, const char *tgt, const char *fs,
		    unsigned long flags, const char *data)
{
	if (mount(src, tgt, fs, flags, data) != 0) {
		/* devtmpfs may be missing on NOMMU/2.4 trees; try tmpfs */
		if (strcmp(fs, "devtmpfs") == 0)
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

	domount("proc", "/proc", "proc", 0, "nosuid,noexec,nodev");
	domount("sysfs", "/sys", "sysfs", 0, "nosuid,noexec,nodev");
	domount("devtmpfs", "/dev", "devtmpfs", 0, "mode=0755,nosuid");
	mkdir("/dev/pts", 0755);
	domount("devpts", "/dev/pts", "devpts", 0, "mode=0620,gid=5,nosuid,noexec");
	/* Writable scratch: root arrives read-only (kernel default and our
	 * initramfs both mount ro); hooks and status files need /tmp. */
	domount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777,nosuid,nodev");
	mount("/", "/", 0, MS_REMOUNT, 0);

	f = fopen("/etc/hostname", "r");
	if (f) {
		if (fgets(host, sizeof host, f)) {
			host[strcspn(host, "\r\n")] = 0;
			if (*host)
				sethostname(host, strlen(host));
		}
		fclose(f);
	}
	if (access("/dev/console", F_OK) != 0) {
		/* No devtmpfs (pre-2.6.32 kernels, e.g. trout): /dev is an
		 * empty tmpfs, so populate it via busybox mdev. */
		system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	}
	/* mdev is unreliable here; the critical nodes are static. Run mdev
	 * unconditionally for the dynamic ones (input events, tty VTs, fb)
	 * and mknod what headless/X logins need regardless. */
	system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	mknod("/dev/urandom", S_IFCHR | 0600, makedev(1, 9));
	mknod("/dev/random", S_IFCHR | 0600, makedev(1, 8));
	mknod("/dev/null", S_IFCHR | 0666, makedev(1, 3));
	mknod("/dev/zero", S_IFCHR | 0666, makedev(1, 5));
	mknod("/dev/ptmx", S_IFCHR | 0666, makedev(5, 2));
	mknod("/dev/tty", S_IFCHR | 0666, makedev(5, 0));
	mknod("/dev/tty0", S_IFCHR | 0620, makedev(4, 0));
	mknod("/dev/tty1", S_IFCHR | 0620, makedev(4, 1));
	mknod("/dev/tty2", S_IFCHR | 0620, makedev(4, 2));
	mknod("/dev/tty3", S_IFCHR | 0620, makedev(4, 3));
	mknod("/dev/console", S_IFCHR | 0600, makedev(5, 1));
	mknod("/dev/fb0", S_IFCHR | 0660, makedev(29, 0));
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
