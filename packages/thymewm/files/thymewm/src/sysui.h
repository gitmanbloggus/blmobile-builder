#ifndef THYMEWM_SYSUI_H
#define THYMEWM_SYSUI_H

#include <stdbool.h>
#include <stddef.h>

/* Hardware controls used by the quick panel and Settings. */
int thyme_sys_volume_get(void);          /* 0-100, -1 when unavailable */
bool thyme_sys_volume_set(int percent);

bool thyme_sys_battery(int *percent, bool *charging); /* capacity + charger state */
int thyme_sys_brightness_get(void);      /* 0-100, -1 when unavailable */
bool thyme_sys_brightness_set(int percent);

bool thyme_sys_wifi_available(void);
bool thyme_sys_wifi_get(void);
bool thyme_sys_wifi_set(bool on);

/* Wi-Fi association helpers (iw / wpa_supplicant / udhcpc). */
#define THYME_WIFI_MAX 16
typedef struct {
    char ssid[64];
    char bssid[18];
    int signal;          /* dBm, e.g. -45 */
    int freq;            /* MHz */
    bool secure;         /* WEP/WPA/WPA2 */
} thyme_wifi_net_t;

int thyme_sys_wifi_scan(thyme_wifi_net_t *out, int max);
bool thyme_sys_wifi_link(char *ssid, size_t ssid_cap);
bool thyme_sys_wifi_ip(char *ip, size_t ip_cap);
bool thyme_sys_wifi_connect(const char *ssid, const char *passphrase,
                            char *err, size_t err_cap);
bool thyme_sys_wifi_disconnect(void);
bool thyme_sys_wifi_start_dhcp(void);

bool thyme_sys_bluetooth_available(void);
bool thyme_sys_bluetooth_get(void);
bool thyme_sys_bluetooth_set(bool on);
bool thyme_sys_bluetooth_name(char *out, size_t cap);
bool thyme_sys_bluetooth_discoverable_get(void);
bool thyme_sys_bluetooth_discoverable_set(bool on);

#define THYME_BT_MAX 12
typedef struct {
    char addr[18];
    char name[64];
    int dev_class;
    int rssi;
} thyme_bt_dev_t;

int thyme_sys_bluetooth_scan(thyme_bt_dev_t *out, int max);

#endif /* THYMEWM_SYSUI_H */
