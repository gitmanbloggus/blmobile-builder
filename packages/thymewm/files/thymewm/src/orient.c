#include "orient.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ORIENT_I2C_DEV "/dev/i2c-0"
#define ORIENT_I2C_SLAVE_FORCE 0x0706

/* Motorola Backflip: ST LIS331DLH */
#define LIS_I2C_ADDR 0x18
#define LIS_REG_WHO_AM_I 0x0F
#define LIS_REG_CTRL1 0x20
#define LIS_REG_CTRL4 0x23
#define LIS_REG_OUT_X_L 0x28
#define LIS_WHO_AM_I_VAL 0x32

/* HTC Dream: AKM AK8976A on i2c-0 @ 0x1C.  It is powered through the
 * CPLD (I2C pull, 32 kHz clock, reset) and has no mainline DT node, so
 * drive the CPLD GPIOs via sysfs and bit the documented ECS registers
 * directly, just like the old akm8976 driver does. */
#define AKM_I2C_ADDR 0x1C
#define AKM_REG_ST 0xC0
#define AKM_REG_MS1 0xE0
#define AKM_REG_MS2 0xE1
#define AKM_REG_MS3 0xE2
#define AKM_MODE_MEASURE_SNG 0x10
/* CPLD lines (0x98000000.gpio, board-trout MISC3/MISC4/MISC5): */
#define CPLD_LINE_I2C_PULL 10
#define CPLD_LINE_COMPASS_RST 18
#define CPLD_LINE_COMPASS_32K 27
#define AKM_AX0 179
#define AKM_AY0 121
#define AKM_AZ0 140

enum orient_kind { ORIENT_LIS331 = 0, ORIENT_AK8976 };

struct thyme_orient {
    int fd;
    enum orient_kind kind;
};

static void orient_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int orient_write_reg(int fd, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return write(fd, b, sizeof(b)) == (ssize_t)sizeof(b) ? 0 : -1;
}

static int orient_read_regs(int fd, uint8_t reg, uint8_t *buf, size_t n)
{
    if (write(fd, &reg, 1) != 1) return -1;
    if (read(fd, buf, n) != (ssize_t)n) return -1;
    return 0;
}

static void orient_load_i2c_dev(void)
{
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execl("/bin/busybox", "busybox", "modprobe", "i2c-dev", (char *)NULL);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
}

static int write_text_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = (ssize_t)strlen(text);
    ssize_t w = write(fd, text, (size_t)n);
    close(fd);
    return w == n ? 0 : -1;
}

static int cpld_gpio_base(void)
{
    DIR *d = opendir("/sys/class/gpio");
    if (!d) return -1;
    struct dirent *de;
    int base = -1;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "gpiochip", 8) != 0) continue;
        char path[256], label[128] = {0};
        snprintf(path, sizeof(path), "/sys/class/gpio/%s/label", de->d_name);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t n = read(fd, label, sizeof(label) - 1);
        close(fd);
        if (n <= 0) continue;
        label[n] = '\0';
        if (strstr(label, "98000000.gpio")) {
            snprintf(path, sizeof(path), "/sys/class/gpio/%s/base", de->d_name);
            fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                n = read(fd, label, sizeof(label) - 1);
                close(fd);
                if (n > 0) base = atoi(label);
            }
            break;
        }
    }
    closedir(d);
    return base;
}

static void cpld_gpio_out(int line, int value)
{
    char path[256], num[32];
    int base = cpld_gpio_base();
    if (base < 0) return;
    int g = base + line;
    snprintf(num, sizeof(num), "%d", g);
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", g);
    if (access(path, F_OK) != 0)
        write_text_file("/sys/class/gpio/export", num);
    write_text_file(path, "out");
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", g);
    write_text_file(path, value ? "1" : "0");
}

static void orient_akm_power_on(void)
{
    cpld_gpio_out(CPLD_LINE_I2C_PULL, 1);
    cpld_gpio_out(CPLD_LINE_COMPASS_32K, 1);
    cpld_gpio_out(CPLD_LINE_COMPASS_RST, 0);
    orient_ms(600);
    cpld_gpio_out(CPLD_LINE_COMPASS_RST, 1);
    orient_ms(1000);
}

static int orient_open_akm(int fd)
{
    if (ioctl(fd, ORIENT_I2C_SLAVE_FORCE, AKM_I2C_ADDR) < 0 &&
        ioctl(fd, I2C_SLAVE, AKM_I2C_ADDR) < 0)
        return -1;
    /* Same defaults as the SHR akm8976 driver: MS2 = AINT|SNG|MCS|MKS,
     * MS3 = INTEN; then a single measurement is enough to verify the
     * chip is present and answering. */
    uint8_t init[3] = { AKM_REG_MS2, 0xAF, 0x04 };
    if (write(fd, init, sizeof(init)) != (ssize_t)sizeof(init))
        return -1;
    return 0;
}

static int orient_open_lis(int fd)
{
    if (ioctl(fd, ORIENT_I2C_SLAVE_FORCE, LIS_I2C_ADDR) < 0 &&
        ioctl(fd, I2C_SLAVE, LIS_I2C_ADDR) < 0)
        return -1;
    uint8_t who = 0;
    if (orient_read_regs(fd, LIS_REG_WHO_AM_I, &who, 1) < 0 ||
        who != LIS_WHO_AM_I_VAL)
        return -1;
    /* Configure ourselves: BDU=1, little-endian (BLE=0), +/-2g, normal mode
     * 50 Hz with all axes enabled. The stock mainline IIO driver leaves the
     * chip's BLE bit set and mis-decodes its big-endian samples. */
    if (orient_write_reg(fd, LIS_REG_CTRL4, 0x80) < 0 ||
        orient_write_reg(fd, LIS_REG_CTRL1, 0x27) < 0)
        return -1;
    orient_ms(60);
    return 0;
}

static int orient_open_i2c(enum orient_kind *kind)
{
    int fd = -1;
    bool asked_modprobe = false;
    for (int i = 0; i < 12; i++) {
        fd = open(ORIENT_I2C_DEV, O_RDWR | O_CLOEXEC);
        if (fd >= 0) break;
        if (!asked_modprobe && access(ORIENT_I2C_DEV, F_OK) != 0) {
            asked_modprobe = true;
            orient_load_i2c_dev();
        }
        orient_ms(100);
    }
    if (fd < 0) return -1;
    if (orient_open_lis(fd) == 0) {
        *kind = ORIENT_LIS331;
        return fd;
    }
    orient_akm_power_on();
    for (int attempt = 0; attempt < 6; attempt++) {
        if (orient_open_akm(fd) == 0) {
            *kind = ORIENT_AK8976;
            /* Let the first conversion settle before the caller reads. */
            orient_ms(100);
            return fd;
        }
        orient_ms(150);
    }
    close(fd);
    return -1;
}

thyme_orient_t *thyme_orient_create(void)
{
    enum orient_kind kind = ORIENT_LIS331;
    int fd = orient_open_i2c(&kind);
    if (fd < 0) return NULL;
    thyme_orient_t *o = calloc(1, sizeof(*o));
    if (!o) {
        close(fd);
        return NULL;
    }
    o->fd = fd;
    o->kind = kind;
    return o;
}

void thyme_orient_destroy(thyme_orient_t *o)
{
    if (!o) return;
    if (o->fd >= 0) close(o->fd);
    free(o);
}

bool thyme_orient_read(thyme_orient_t *o, int *x, int *y, int *z)
{
    if (!o || o->fd < 0) return false;
    if (o->kind == ORIENT_AK8976) {
        uint8_t cmd[2] = { AKM_REG_MS1, AKM_MODE_MEASURE_SNG };
        uint8_t b[32];
        if (write(o->fd, cmd, sizeof(cmd)) != (ssize_t)sizeof(cmd))
            return false;
        orient_ms(20);
        uint8_t reg = AKM_REG_ST;
        if (write(o->fd, &reg, 1) != 1) return false;
        if (read(o->fd, b, sizeof(b)) != (ssize_t)sizeof(b)) return false;
        /* SHR/sensors layout decoded on the phone: b[5]=AX, b[6]=AZ,
         * b[7]=AY, ~19 counts/g, flat offsets ~179/121/140. The Dream's
         * X+ (keyboard side down) maps to RandR "left" = 90 deg, so
         * board X = -(AX-AX0), board Y = +(AY-AY0). */
        int dx = (int)b[5] - AKM_AX0;
        int dy = (int)b[7] - AKM_AY0;
        int dz = (int)b[6] - AKM_AZ0;
        if (x) *x = -dx * 16;
        if (y) *y = dy * 16;
        if (z) *z = dz * 16;
        return true;
    }
    uint8_t b[6];
    uint8_t reg = (uint8_t)(LIS_REG_OUT_X_L | 0x80);
    if (write(o->fd, &reg, 1) != 1) return false;
    if (read(o->fd, b, sizeof(b)) != (ssize_t)sizeof(b)) return false;
    int cx = (int16_t)(((uint16_t)b[1] << 8) | b[0]) / 16;
    int cy = (int16_t)(((uint16_t)b[3] << 8) | b[2]) / 16;
    int cz = (int16_t)(((uint16_t)b[5] << 8) | b[4]) / 16;
    /* Apply the Backflip mount matrix (same as stock Android axes):
     * board X = -chip Y, board Y = chip X, board Z = chip Z. */
    if (x) *x = -cy;
    if (y) *y = cx;
    if (z) *z = cz;
    return true;
}

int thyme_orient_rotation_from_xyz(int x, int y, int z)
{
    int ax = x < 0 ? -x : x;
    int ay = y < 0 ? -y : y;
    int az = z < 0 ? -z : z;
    (void)az;
    /* Truly flat: no in-plane gravity component to read; keep the current
     * orientation. The Backflip's keyboard/hinge props it by ~10 degrees in
     * landscape, so a small in-plane component still gives a stable axis. */
    int planar = ax > ay ? ax : ay;
    if (planar < 120) return -1;
    if (ax > ay) {
        /* Device rotated clockwise 90 (top edge to the right): gravity along -X. */
        return x < 0 ? 90 : 270;
    }
    /* Upright portrait: gravity along +Y; upside down along -Y. */
    return y >= 0 ? 0 : 180;
}
