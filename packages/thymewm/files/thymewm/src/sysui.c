#include "sysui.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>

#if defined(__linux__)
#include <net/if.h>
#include <sound/asound.h>
#endif

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define THYME_VOLUME_CONTROL "Master Playback Volume"
#define THYME_BT_HCIDEVUP 0x400448c9U
#define THYME_BT_HCIDEVDOWN 0x400448caU
#define THYME_BT_HCIGETDEVINFO 0x800448d3U
#define THYME_BT_HCI_UP (1U << 0)
#define THYME_BT_HCI_RUNNING (1U << 2)
#define THYME_BT_BTPROTO_HCI 1
struct thyme_hci_dev_info {
    uint16_t dev_id;
    char name[8];
    uint8_t bdaddr[6];
    uint32_t flags;
    uint8_t type;
    uint8_t features[8];
    uint32_t pkt_type;
    uint32_t link_policy;
    uint32_t link_mode;
    uint16_t acl_mtu;
    uint16_t acl_pkts;
    uint16_t sco_mtu;
    uint16_t sco_pkts;
    uint32_t stats[10];
};
struct thyme_sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

#if defined(__linux__)
static int open_alsa_ctl(void)
{
    for (int card = 0; card < 4; card++) {
        char path[64];
        snprintf(path, sizeof(path), "/dev/snd/controlC%d", card);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd >= 0) return fd;
    }
    return -1;
}

static void fill_alsa_id(struct snd_ctl_elem_id *id)
{
    memset(id, 0, sizeof(*id));
    id->iface = SNDRV_CTL_ELEM_IFACE_MIXER;
    id->device = 0;
    id->subdevice = 0;
    id->index = 0;
    /* snd_ctl_elem_id.name is a fixed 44-byte field. */
    memcpy(id->name, THYME_VOLUME_CONTROL, sizeof(THYME_VOLUME_CONTROL));
}
#endif

int thyme_sys_volume_get(void)
{
#if defined(__linux__)
    int fd = open_alsa_ctl();
    if (fd < 0) return -1;
    struct snd_ctl_elem_value v;
    memset(&v, 0, sizeof(v));
    fill_alsa_id(&v.id);
    int out = -1;
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) == 0) {
        long val = v.value.integer.value[0];
        if (val >= 0 && val <= 100) out = (int)val;
    }
    close(fd);
    return out;
#else
    return -1;
#endif
}

bool thyme_sys_volume_set(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
#if defined(__linux__)
    int fd = open_alsa_ctl();
    if (fd < 0) return false;
    struct snd_ctl_elem_value v;
    memset(&v, 0, sizeof(v));
    fill_alsa_id(&v.id);
    v.value.integer.value[0] = percent;
    bool ok = ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) >= 0;
    close(fd);
    return ok;
#else
    (void)percent;
    return false;
#endif
}

static bool read_sys_int(const char *dir, const char *name, int *out)
{
    char path[600];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof(path)) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    int v = 0;
    int got = fscanf(f, "%d", &v);
    fclose(f);
    if (got != 1) return false;
    if (out) *out = v;
    return true;
}

static bool read_sys_str(const char *dir, const char *name, char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    char path[600];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n < 0 || (size_t)n >= sizeof(path)) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (!ok) return false;
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' ||
                       out[len - 1] == ' ' || out[len - 1] == '\t')) {
        out[--len] = '\0';
    }
    return true;
}

bool thyme_sys_battery(int *percent, bool *charging)
{
    if (percent) *percent = 0;
    if (charging) *charging = false;
#if defined(__linux__)
    const char *base = getenv("THYMEWM_POWER_SUPPLY_DIR");
    if (!base || !base[0]) base = "/sys/class/power_supply";
    DIR *d = opendir(base);
    if (!d) return false;
    bool have_pct = false;
    bool charge = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char dir[512];
        snprintf(dir, sizeof(dir), "%s/%s", base, ent->d_name);
        char type[32] = "";
        if (!read_sys_str(dir, "type", type, sizeof(type))) continue;
        char status[32] = "";
        read_sys_str(dir, "status", status, sizeof(status));
        int online = 0;
        bool have_online = read_sys_int(dir, "online", &online);
        if (strcmp(type, "Battery") == 0) {
            int cap = -1;
            if (!have_pct && read_sys_int(dir, "capacity", &cap) && cap >= 0 && cap <= 100) {
                if (percent) *percent = cap;
                have_pct = true;
            }
            if (!have_pct) {
                char level[32] = "";
                if (read_sys_str(dir, "capacity_level", level, sizeof(level))) {
                    int approx = -1;
                    if (strcasecmp(level, "Full") == 0) approx = 100;
                    else if (strcasecmp(level, "High") == 0) approx = 80;
                    else if (strcasecmp(level, "Medium") == 0 || strcasecmp(level, "Normal") == 0) approx = 50;
                    else if (strcasecmp(level, "Low") == 0) approx = 20;
                    else if (strcasecmp(level, "Critical") == 0) approx = 5;
                    if (approx >= 0) {
                        if (percent) *percent = approx;
                        have_pct = true;
                    }
                }
            }
            if (strcasecmp(status, "Charging") == 0) charge = true;
        } else if (strcmp(type, "USB") == 0 || strcmp(type, "Mains") == 0 ||
                   strcmp(type, "AC") == 0) {
            if ((have_online && online != 0) || strcasecmp(status, "Charging") == 0) {
                charge = true;
            }
        }
    }
    closedir(d);
    if (charging) *charging = charge;
    return have_pct;
#else
    return false;
#endif
}

static bool find_backlight(char *dir_out, size_t cap, int *max_out)
{
#if defined(__linux__)
    const char *base = "/sys/class/backlight";
    DIR *d = opendir(base);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            char path[512];
            snprintf(path, sizeof(path), "%s/%s/max_brightness", base, ent->d_name);
            FILE *f = fopen(path, "r");
            if (!f) continue;
            int max = 0;
            int got = fscanf(f, "%d", &max);
            fclose(f);
            if (got == 1 && max > 0) {
                snprintf(dir_out, cap, "%s/%s", base, ent->d_name);
                *max_out = max;
                closedir(d);
                return true;
            }
        }
        closedir(d);
    }
#endif
    (void)dir_out;
    (void)cap;
    (void)max_out;
    return false;
}

int thyme_sys_brightness_get(void)
{
#if defined(__linux__)
    char dir[512];
    int max = 0;
    if (!find_backlight(dir, sizeof(dir), &max)) return -1;
    char path[600];
    snprintf(path, sizeof(path), "%s/brightness", dir);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int val = 0;
    int got = fscanf(f, "%d", &val);
    fclose(f);
    if (got != 1) return -1;
    int pct = (val * 100 + max / 2) / max;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct;
#else
    return -1;
#endif
}

bool thyme_sys_brightness_set(int percent)
{
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
#if defined(__linux__)
    char dir[512];
    int max = 0;
    if (!find_backlight(dir, sizeof(dir), &max)) return false;
    int val = (percent * max + 50) / 100;
    if (val < 1) val = 1;
    if (val > max) val = max;
    char path[600];
    snprintf(path, sizeof(path), "%s/brightness", dir);
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[24];
    int n = snprintf(buf, sizeof(buf), "%d\n", val);
    ssize_t wr = write(fd, buf, (size_t)n);
    close(fd);
    return wr == n;
#else
    (void)percent;
    return false;
#endif
}

bool thyme_sys_wifi_available(void)
{
#if defined(__linux__)
    return if_nametoindex("wlan0") != 0;
#else
    return false;
#endif
}

bool thyme_sys_wifi_get(void)
{
#if defined(__linux__)
    if (access("/tmp/thyme-wifi-off", F_OK) == 0) return false;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "wlan0");
    bool up = false;
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) up = (ifr.ifr_flags & IFF_UP) != 0;
    close(fd);
    return up;
#else
    return false;
#endif
}

static void wifi_stop_services(void);
static void wifi_flush_iface(void);
static bool bt_hci_is_up(void);

bool thyme_sys_wifi_set(bool on)
{
#if defined(__linux__)
    if (!on) {
        int flag = open("/tmp/thyme-wifi-off", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (flag >= 0) close(flag);
        wifi_stop_services();
        wifi_flush_iface();
        /* Keep wlan0 IFF_UP: the wl1251 SDIO runtime-power cycle cannot
         * reliably re-probe the card after taking the interface down. */
        return true;
    }
    unlink("/tmp/thyme-wifi-off");
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "wlan0");
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) {
        close(fd);
        return false;
    }
    ifr.ifr_flags |= IFF_UP;
    bool ok = ioctl(fd, SIOCSIFFLAGS, &ifr) == 0;
    close(fd);
    return ok;
#else
    (void)on;
    return false;
#endif
}

bool thyme_sys_bluetooth_available(void)
{
    struct stat st;
    return stat("/sys/class/bluetooth/hci0", &st) == 0;
}

bool thyme_sys_bluetooth_get(void)
{
#if defined(__linux__)
    if (!thyme_sys_bluetooth_available()) return false;
    return bt_hci_is_up();
#else
    return false;
#endif
}

bool thyme_sys_bluetooth_set(bool on)
{
#if defined(__linux__)
    if (!thyme_sys_bluetooth_available()) return false;
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, 1 /* BTPROTO_HCI */);
    if (fd < 0) return false;
    unsigned long req = on ? THYME_BT_HCIDEVUP : THYME_BT_HCIDEVDOWN;
    bool ok = ioctl(fd, req, 0) == 0 || errno == EALREADY;
    close(fd);
    return ok;
#else
    (void)on;
    return false;
#endif
}


/* ------------------------------------------------------------------------- */
/* Wi-Fi scan / association and Bluetooth helpers                            */
/* ------------------------------------------------------------------------- */

#if defined(__linux__)
static int exec_tool(const char *const argv[])
{
    static const char *const dirs[] = {"/usr/sbin/", "/usr/bin/", "/sbin/", "/bin/"};
    const char *name = argv[0];
    char path[128];
    if (strchr(name, '/')) {
        execv(name, (char *const *)argv);
        return -1;
    }
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(path, sizeof(path), "%s%s", dirs[i], name);
        execv(path, (char *const *)argv);
    }
    execvp(name, (char *const *)argv);
    return -1;
}

static int run_capture(const char *const argv[], char *out, size_t out_cap,
                       int timeout_ms)
{
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]); close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(fds[0]); close(fds[1]);
        exec_tool(argv);
        _exit(127);
    }
    close(fds[1]);
    if (out && out_cap) out[0] = '\0';
    size_t used = 0;
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int status = -1;
    bool exited = false;
    bool timed_out = false;
    for (;;) {
        struct pollfd pfd = {.fd = fds[0], .events = POLLIN};
        int remaining = timeout_ms;
        if (timeout_ms > 0) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
                           (now.tv_nsec - start.tv_nsec) / 1000000L;
            remaining = timeout_ms - (int)elapsed;
            if (remaining <= 0) { timed_out = true; break; }
        }
        int pr = poll(&pfd, 1, remaining > 200 ? 200 : remaining);
        if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
            char buf[1024];
            ssize_t n = read(fds[0], buf, sizeof(buf));
            if (n > 0) {
                if (out && out_cap > 1) {
                    size_t room = out_cap - 1 - used;
                    size_t take = (size_t)n < room ? (size_t)n : room;
                    if (take) {
                        memcpy(out + used, buf, take);
                        used += take;
                        out[used] = '\0';
                    }
                }
            } else if (n == 0) {
                break;
            }
        }
        if (!exited) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) exited = true;
            else if (w < 0) { exited = true; status = -1; }
        } else if (pr == 0) {
            /* child exited and pipe is drained */
            char tail[64];
            ssize_t n;
            while ((n = read(fds[0], tail, sizeof(tail))) > 0) {
                if (out && out_cap > 1) {
                    size_t room = out_cap - 1 - used;
                    size_t take = (size_t)n < room ? (size_t)n : room;
                    if (take) {
                        memcpy(out + used, tail, take);
                        used += take;
                        out[used] = '\0';
                    }
                }
            }
            break;
        }
    }
    close(fds[0]);
    if (!exited) {
        if (!timed_out) {
            /* EOF on the pipe: the child has closed stdout and is exiting;
             * reap it instead of racing waitpid/read and killing it. */
            pid_t w;
            do {
                w = waitpid(pid, &status, 0);
            } while (w < 0 && errno == EINTR);
            exited = (w == pid);
        }
        if (!exited) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return -1;
        }
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static pid_t spawn_detached(const char *const argv[])
{
    pid_t pid = fork();
    if (pid != 0) return pid;
    setsid();
    int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
    exec_tool(argv);
    _exit(127);
}

static void run_quick(const char *const argv[])
{
    pid_t pid = fork();
    if (pid != 0) {
        if (pid > 0) waitpid(pid, NULL, 0);
        return;
    }
    int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
    exec_tool(argv);
    _exit(127);
}

static void kill_by_name(const char *name)
{
    const char *argv[] = {"killall", "-q", name, NULL};
    run_quick(argv);
}

static bool pidfile_alive(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    long pid = 0;
    bool ok = fscanf(f, "%ld", &pid) == 1 && pid > 1 && kill((pid_t)pid, 0) == 0;
    fclose(f);
    return ok;
}

static void trim_line(char *s)
{
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
}

static void wpa_escape(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    if (!dst || cap == 0) return;
    for (const unsigned char *p = (const unsigned char *)src; p && *p; p++) {
        if (*p == '"' || *p == '\\') {
            if (o + 2 >= cap) break;
            dst[o++] = '\\';
            dst[o++] = (char)*p;
        } else if (*p >= 0x20 && *p != 0x7f) {
            if (o + 1 >= cap) break;
            dst[o++] = (char)*p;
        }
    }
    dst[o] = '\0';
}

static void wifi_flush_iface(void)
{
    const char *delroute[] = {"ip", "route", "del", "default", "dev", "wlan0", NULL};
    run_capture(delroute, NULL, 0, 2000);
    const char *flush[] = {"ip", "addr", "flush", "dev", "wlan0", NULL};
    run_capture(flush, NULL, 0, 2000);
}

static void wifi_stop_services(void)
{
    kill_by_name("wpa_supplicant");
    kill_by_name("udhcpc");
    unlink("/run/wpa_supplicant.wlan0.pid");
    unlink("/run/udhcpc.wlan0.pid");
    unlink("/run/wpa_supplicant/wlan0");
}

bool thyme_sys_wifi_link(char *ssid, size_t ssid_cap)
{
    if (ssid && ssid_cap) ssid[0] = '\0';
    char out[2048];
    const char *argv[] = {"iw", "dev", "wlan0", "link", NULL};
    if (run_capture(argv, out, sizeof(out), 3000) != 0) return false;
    if (strstr(out, "Not connected")) return false;
    bool found = false;
    char *save = NULL;
    for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        if (strncmp(line, "SSID:", 5) == 0) {
            char *v = line + 5;
            while (*v == ' ' || *v == '\t') v++;
            trim_line(v);
            if (ssid && ssid_cap) snprintf(ssid, ssid_cap, "%s", v);
            found = true;
        }
    }
    return found;
}

bool thyme_sys_wifi_ip(char *ip, size_t ip_cap)
{
    if (ip && ip_cap) ip[0] = '\0';
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0) return false;
    bool ok = false;
    for (struct ifaddrs *ifa = ifs; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(ifa->ifa_name, "wlan0") != 0) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, ip, (socklen_t)ip_cap)) ok = true;
        break;
    }
    freeifaddrs(ifs);
    return ok;
}

bool thyme_sys_wifi_connect(const char *ssid, const char *passphrase,
                            char *err, size_t err_cap)
{
    if (err && err_cap) err[0] = '\0';
    if (!ssid || !ssid[0]) {
        if (err && err_cap) snprintf(err, err_cap, "Missing network name");
        return false;
    }
    if (strlen(ssid) > 32) {
        if (err && err_cap) snprintf(err, err_cap, "SSID is too long");
        return false;
    }
    size_t plen = passphrase ? strlen(passphrase) : 0;
    if (plen > 0 && (plen < 8 || plen > 63)) {
        if (err && err_cap) snprintf(err, err_cap, "Password must be 8-63 characters");
        return false;
    }
    if (!thyme_sys_wifi_available()) {
        if (err && err_cap) snprintf(err, err_cap, "No Wi-Fi adapter");
        return false;
    }
    if (!thyme_sys_wifi_set(true) || !thyme_sys_wifi_get()) {
        if (err && err_cap) snprintf(err, err_cap, "Could not bring up wlan0");
        return false;
    }
    char esc_ssid[160], esc_psk[320];
    wpa_escape(esc_ssid, sizeof(esc_ssid), ssid);
    wpa_escape(esc_psk, sizeof(esc_psk), passphrase ? passphrase : "");
    const char *tmp = "/etc/wpa_supplicant.conf.tmp";
    const char *dst = "/etc/wpa_supplicant.conf";
    FILE *f = fopen(tmp, "w");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, "Cannot write Wi-Fi config");
        return false;
    }
    chmod(tmp, 0600);
    fprintf(f, "ctrl_interface=/run/wpa_supplicant\n"
               "update_config=1\n"
               "country=US\n\n"
               "network={\n"
               "\tssid=\"%s\"\n", esc_ssid);
    if (plen > 0) fprintf(f, "\tpsk=\"%s\"\n", esc_psk);
    else fprintf(f, "\tkey_mgmt=NONE\n");
    fprintf(f, "\tscan_ssid=1\n}\n");
    if (fclose(f) != 0) {
        remove(tmp);
        if (err && err_cap) snprintf(err, err_cap, "Cannot write Wi-Fi config");
        return false;
    }
    if (rename(tmp, dst) != 0) {
        remove(tmp);
        if (err && err_cap) snprintf(err, err_cap, "Cannot replace Wi-Fi config");
        return false;
    }
    wifi_stop_services();
    wifi_flush_iface();
    mkdir("/run/wpa_supplicant", 0755);
    mkdir("/var/log", 0755);
    unlink("/run/wpa_supplicant/wlan0");
    usleep(200000);
    const char *wpa_argv[] = {
        "wpa_supplicant", "-B", "-P/run/wpa_supplicant.wlan0.pid",
        "-Dnl80211", "-iwlan0", "-c/etc/wpa_supplicant.conf",
        "-f/var/log/wpa_supplicant.log", NULL
    };
    run_quick(wpa_argv);
    bool started = false;
    for (int i = 0; i < 20; i++) {
        if (pidfile_alive("/run/wpa_supplicant.wlan0.pid")) { started = true; break; }
        usleep(50000);
    }
    if (!started) {
        if (err && err_cap) snprintf(err, err_cap, "Could not start wpa_supplicant");
        return false;
    }
    unlink("/run/udhcpc.wlan0.pid");
    /* Start DHCP immediately; udhcpc keeps retrying while wpa associates. */
    thyme_sys_wifi_start_dhcp();
    return true;
}

bool thyme_sys_wifi_start_dhcp(void)
{
    if (pidfile_alive("/run/udhcpc.wlan0.pid")) return true;
    mkdir("/run", 0755);
    const char *script = "/etc/udhcpc.script";
    const char *argv[] = {
        "udhcpc", "-b", "-i", "wlan0", "-p", "/run/udhcpc.wlan0.pid",
        "-s", script, "-t", "5", "-T", "2", NULL
    };
    bool have_script = access(script, X_OK) == 0;
    if (!have_script) {
        const char *fallback[] = {
            "udhcpc", "-b", "-i", "wlan0", "-p", "/run/udhcpc.wlan0.pid",
            "-t", "5", "-T", "2", NULL
        };
        return spawn_detached(fallback) > 0;
    }
    return spawn_detached(argv) > 0;
}

bool thyme_sys_wifi_disconnect(void)
{
    wifi_stop_services();
    wifi_flush_iface();
    return true;
}

static int wifi_net_cmp(const void *a, const void *b)
{
    const thyme_wifi_net_t *na = (const thyme_wifi_net_t *)a;
    const thyme_wifi_net_t *nb = (const thyme_wifi_net_t *)b;
    return nb->signal - na->signal;
}

static void wifi_add_net(thyme_wifi_net_t *list, int *count, int max,
                         const thyme_wifi_net_t *net)
{
    if (!net->ssid[0]) return;
    for (int i = 0; i < *count; i++) {
        if (strcmp(list[i].ssid, net->ssid) == 0) {
            if (net->signal > list[i].signal) list[i] = *net;
            return;
        }
    }
    if (*count < max) list[(*count)++] = *net;
}

int thyme_sys_wifi_scan(thyme_wifi_net_t *out, int max)
{
    if (!out || max <= 0) return 0;
    if (!thyme_sys_wifi_available()) return -1;
    if (!thyme_sys_wifi_get()) return 0;
    const size_t cap = 65536;
    char *buf = malloc(cap);
    if (!buf) return -1;
    const char *argv[] = {"iw", "dev", "wlan0", "scan", NULL};
    int rc = run_capture(argv, buf, cap, 9000);
    if (rc != 0) {
        usleep(300000);
        rc = run_capture(argv, buf, cap, 9000);
    }
    int count = 0;
    thyme_wifi_net_t cur;
    bool have_bss = false;
    memset(&cur, 0, sizeof(cur));
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        if (strncmp(line, "BSS ", 4) == 0) {
            if (have_bss) wifi_add_net(out, &count, max, &cur);
            memset(&cur, 0, sizeof(cur));
            have_bss = true;
            snprintf(cur.bssid, sizeof(cur.bssid), "%.17s", line + 4);
        } else if (!have_bss) {
            continue;
        } else if (strncmp(line, "freq:", 5) == 0) {
            cur.freq = atoi(line + 5);
        } else if (strncmp(line, "signal:", 7) == 0) {
            cur.signal = (int)atof(line + 7);
        } else if (strncmp(line, "SSID:", 5) == 0) {
            char *v = line + 5;
            while (*v == ' ' || *v == '\t') v++;
            trim_line(v);
            snprintf(cur.ssid, sizeof(cur.ssid), "%s", v);
        } else if (strncmp(line, "capability:", 11) == 0) {
            const char *p = strchr(line, '(');
            if (p) {
                unsigned long capbits = strtoul(p + 1, NULL, 16);
                if (capbits & 0x0010) cur.secure = true; /* Privacy */
            }
        } else if (strncmp(line, "RSN:", 4) == 0 || strncmp(line, "WPA:", 4) == 0 ||
                   strncmp(line, "WEP:", 4) == 0) {
            cur.secure = true;
        }
    }
    if (have_bss) wifi_add_net(out, &count, max, &cur);
    free(buf);
    qsort(out, (size_t)count, sizeof(out[0]), wifi_net_cmp);
    return rc == 0 ? count : (count > 0 ? count : -1);
}
#endif /* __linux__ */

/* Bluetooth adapter helpers use the raw HCI socket ABI, like motus-bt. */
#if defined(__linux__)
#include <sys/time.h>
#define THYME_BT_HCI_CHANNEL_RAW 0
#define THYME_BT_HCI_OP_SET_SCAN_ENABLE 0x0c1a
#define THYME_BT_HCI_OP_WRITE_LOCAL_NAME 0x0c13
#define THYME_BT_HCI_OP_READ_LOCAL_NAME 0x0c14
#define THYME_BT_HCI_OP_READ_BD_ADDR 0x1009


static int bt_hci_cmd(uint16_t opcode, const uint8_t *param, int plen,
                      uint8_t *resp, int resp_cap)
{
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, 1);
    if (fd < 0) return -1;
    struct thyme_sockaddr_hci addr;
    memset(&addr, 0, sizeof(addr));
    addr.hci_family = AF_BLUETOOTH;
    addr.hci_dev = 0;
    addr.hci_channel = THYME_BT_HCI_CHANNEL_RAW;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    uint8_t pkt[260];
    if (plen > 255) plen = 255;
    pkt[0] = 0x01; /* HCI_COMMAND_PKT */
    pkt[1] = (uint8_t)(opcode & 0xff);
    pkt[2] = (uint8_t)(opcode >> 8);
    pkt[3] = (uint8_t)plen;
    if (plen > 0 && param) memcpy(pkt + 4, param, (size_t)plen);
    if (write(fd, pkt, (size_t)(4 + plen)) < 0) {
        close(fd);
        return -1;
    }
    struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int rc = -1;
    uint8_t ev[260];
    for (int tries = 0; tries < 32; tries++) {
        ssize_t n = read(fd, ev, sizeof(ev));
        if (n < 3) break;
        if (ev[0] != 0x04) continue; /* HCI_EVENT_PKT */
        uint8_t evt = ev[1];
        if (evt == 0x0e && n >= 6) { /* Command Complete */
            uint16_t op = (uint16_t)ev[4] | ((uint16_t)ev[5] << 8);
            if (op != opcode) continue;
            uint8_t status = ev[6];
            if (resp && resp_cap > 0) {
                int rlen = (int)n - 7;
                if (rlen > resp_cap) rlen = resp_cap;
                if (rlen > 0) memcpy(resp, ev + 7, (size_t)rlen);
            }
            rc = status == 0 ? 0 : (int)status + 1;
            break;
        } else if (evt == 0x0f && n >= 7) { /* Command Status */
            uint16_t op = (uint16_t)ev[5] | ((uint16_t)ev[6] << 8);
            if (op != opcode) continue;
            rc = ev[4] == 0 ? 0 : (int)ev[4] + 1;
            break;
        }
    }
    close(fd);
    return rc;
}

bool thyme_sys_bluetooth_name(char *out, size_t cap)
{
    if (out && cap) out[0] = '\0';
    if (!thyme_sys_bluetooth_available()) return false;
    uint8_t resp[256];
    memset(resp, 0, sizeof(resp));
    if (bt_hci_cmd(THYME_BT_HCI_OP_READ_LOCAL_NAME, NULL, 0, resp, sizeof(resp)) != 0)
        return false;
    if (out && cap) {
        size_t n = 0;
        while (n + 1 < cap && n < 248 && resp[n]) {
            unsigned char c = resp[n];
            if (c >= 0x20 && c < 0x7f) out[n] = (char)c;
            else out[n] = ' ';
            n++;
        }
        while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
        out[n] = '\0';
    }
    return true;
}

bool thyme_sys_bluetooth_discoverable_get(void)
{
    if (!thyme_sys_bluetooth_available() || !thyme_sys_bluetooth_get()) return false;
    uint8_t resp[4];
    memset(resp, 0, sizeof(resp));
    /* OGF 0x03 OCF 0x001B = Read Scan Enable -> opcode 0x0C1B */
    if (bt_hci_cmd(0x0c1b, NULL, 0, resp, sizeof(resp)) != 0) return false;
    return (resp[0] & 0x02) != 0;
}

bool thyme_sys_bluetooth_discoverable_set(bool on)
{
    if (!thyme_sys_bluetooth_available()) return false;
    uint8_t scan = on ? 0x03 : 0x00; /* inquiry + page scan */
    /* Write Scan Enable = OGF 0x03 OCF 0x001A = opcode 0x0C1A */
    return bt_hci_cmd(THYME_BT_HCI_OP_SET_SCAN_ENABLE, &scan, 1, NULL, 0) == 0;
}
static bool bt_hci_is_up(void)
{
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, THYME_BT_BTPROTO_HCI);
    if (fd < 0) return false;
    struct thyme_hci_dev_info info;
    memset(&info, 0, sizeof(info));
    info.dev_id = 0;
    bool up = ioctl(fd, THYME_BT_HCIGETDEVINFO, &info) == 0 &&
              (info.flags & THYME_BT_HCI_UP) != 0;
    close(fd);
    return up;
}

static void bt_format_addr(const uint8_t *a, char *out, size_t cap)
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X",
             a[5], a[4], a[3], a[2], a[1], a[0]);
}

static void bt_clean_name(const uint8_t *src, int len, char *out, size_t cap)
{
    size_t o = 0;
    for (int i = 0; i < len && o + 1 < cap; i++) {
        unsigned char c = src[i];
        if (c == 0) break;
        out[o++] = (c >= 0x20 && c < 0x7f) ? (char)c : ' ';
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

static int bt_find_dev(thyme_bt_dev_t *list, int count, const char *addr)
{
    for (int i = 0; i < count; i++)
        if (strcmp(list[i].addr, addr) == 0) return i;
    return -1;
}

static bool bt_remote_name(const char *addr, char *name, size_t cap)
{
    unsigned a[6];
    if (sscanf(addr, "%x:%x:%x:%x:%x:%x", &a[5], &a[4], &a[3], &a[2], &a[1], &a[0]) != 6)
        return false;
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, THYME_BT_BTPROTO_HCI);
    if (fd < 0) return false;
    struct thyme_sockaddr_hci sa;
    memset(&sa, 0, sizeof(sa));
    sa.hci_family = AF_BLUETOOTH;
    sa.hci_dev = 0;
    sa.hci_channel = 0;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(fd); return false; }
    uint8_t pkt[4 + 10];
    pkt[0] = 0x01;
    pkt[1] = 0x19; pkt[2] = 0x04; pkt[3] = 10;
    for (int i = 0; i < 6; i++) pkt[4 + i] = (uint8_t)a[i];
    pkt[10] = 0; pkt[11] = 0; pkt[12] = 0; pkt[13] = 0;
    bool ok = false;
    if (write(fd, pkt, sizeof(pkt)) > 0) {
        struct timeval tv = {.tv_sec = 1, .tv_usec = 500000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        uint8_t ev[260];
        for (int tries = 0; tries < 8; tries++) {
            ssize_t n = read(fd, ev, sizeof(ev));
            if (n < 3) break;
            if (ev[0] != 0x04) continue;
            if (ev[1] == 0x07 && n >= 10) {
                bool match = true;
                for (int i = 0; i < 6; i++) if (ev[4 + i] != (uint8_t)a[i]) match = false;
                if (match && ev[3] == 0) {
                    bt_clean_name(ev + 10, (int)n - 10, name, cap);
                    ok = true;
                    break;
                }
            }
        }
    }
    close(fd);
    return ok;
}

int thyme_sys_bluetooth_scan(thyme_bt_dev_t *out, int max)
{
    if (!out || max <= 0) return 0;
    if (!thyme_sys_bluetooth_available()) return -1;
    if (!bt_hci_is_up()) {
        const char *up[] = {"thyme-bt-placeholder", NULL};
        (void)up;
        thyme_sys_bluetooth_set(true);
        if (!bt_hci_is_up()) return -1;
    }
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, THYME_BT_BTPROTO_HCI);
    if (fd < 0) return -1;
    struct thyme_sockaddr_hci sa;
    memset(&sa, 0, sizeof(sa));
    sa.hci_family = AF_BLUETOOTH;
    sa.hci_dev = 0;
    sa.hci_channel = 0;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(fd); return -1; }
    /* HCI Inquiry: GIAC LAP, length 4 * 1.28s, unlimited responses. */
    uint8_t cmd[4 + 5] = {0x01, 0x01, 0x04, 5, 0x33, 0x8b, 0x9e, 4, 0};
    int count = 0;
    if (write(fd, cmd, sizeof(cmd)) > 0) {
        struct timeval tv = {.tv_sec = 0, .tv_usec = 300000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct timespec start;
        clock_gettime(CLOCK_MONOTONIC, &start);
        bool done = false;
        while (!done) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
                           (now.tv_nsec - start.tv_nsec) / 1000000L;
            if (elapsed > 7000) break;
            uint8_t ev[260];
            ssize_t n = read(fd, ev, sizeof(ev));
            if (n <= 0) continue;
            if (ev[0] != 0x04 || n < 4) continue;
            if (ev[1] == 0x01) { /* Inquiry Complete */
                done = true;
            } else if (ev[1] == 0x02 && n >= 15) { /* Inquiry Result */
                int num = ev[3];
                for (int i = 0; i < num; i++) {
                    const uint8_t *e = ev + 4 + i * 14;
                    if (e + 14 > ev + n) break;
                    char addr[18];
                    bt_format_addr(e, addr, sizeof(addr));
                    if (bt_find_dev(out, count, addr) >= 0) continue;
                    if (count >= max) continue;
                    thyme_bt_dev_t *d = &out[count++];
                    memset(d, 0, sizeof(*d));
                    snprintf(d->addr, sizeof(d->addr), "%s", addr);
                    d->dev_class = ((int)e[8] << 16) | ((int)e[9] << 8) | e[10];
                    d->rssi = 0;
                }
            }
        }
    }
    close(fd);
    /* Resolve names; cap total time so a silent device can't stall the UI. */
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (int i = 0; i < count && i < 4; i++) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
                       (now.tv_nsec - start.tv_nsec) / 1000000L;
        if (elapsed > 3500) break;
        char name[64] = "";
        if (bt_remote_name(out[i].addr, name, sizeof(name)) && name[0])
            snprintf(out[i].name, sizeof(out[i].name), "%s", name);
    }
    return count;
}
#endif /* __linux__ */

#if !defined(__linux__)
int thyme_sys_wifi_scan(thyme_wifi_net_t *out, int max) { (void)out; (void)max; return -1; }
bool thyme_sys_wifi_link(char *ssid, size_t cap) { if (ssid && cap) ssid[0] = 0; return false; }
bool thyme_sys_wifi_ip(char *ip, size_t cap) { if (ip && cap) ip[0] = 0; return false; }
bool thyme_sys_wifi_connect(const char *s, const char *p, char *e, size_t c)
{ (void)s;(void)p; if (e && c) e[0] = 0; return false; }
bool thyme_sys_wifi_disconnect(void) { return false; }
bool thyme_sys_wifi_start_dhcp(void) { return false; }
static void wifi_stop_services(void) {}
bool thyme_sys_bluetooth_name(char *out, size_t cap) { if (out && cap) out[0] = 0; return false; }
bool thyme_sys_bluetooth_discoverable_get(void) { return false; }
bool thyme_sys_bluetooth_discoverable_set(bool on) { (void)on; return false; }
int thyme_sys_bluetooth_scan(thyme_bt_dev_t *out, int max) { (void)out;(void)max; return -1; }
#endif
