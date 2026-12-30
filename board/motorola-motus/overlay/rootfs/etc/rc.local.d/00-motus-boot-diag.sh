#!/bin/sh
# Motorola Backflip bring-up hook (board overlay).
# The initramfs loads these before switch_root; retry here in case that
# failed, and leave a log on the SD card. A boot with dead USB/SSH can
# then still be diagnosed by mounting p3 on a PC.
LOG=/var/log/motus-boot.log
mkdir -p /var/log
: > "$LOG"
{
	echo "--- $(date -u 2>/dev/null || echo boot) ---"
	echo "cmdline: $(cat /proc/cmdline 2>/dev/null)"
	for m in rpmsg_core qcom_smem qcom_smd qcom_smd_rpcrouter \
		 bq27xxx_battery bq27xxx_battery_i2c lm3535_bl mot-charger \
		 leds-pm7500-kbd i2c-dev; do
		# BusyBox modprobe may insert the target before its deps:
		# the second pass is the one that binds.
		modprobe "$m" 2>&1 || modprobe "$m" 2>&1
	done
	echo "--- /proc/modules ---"
	cat /proc/modules 2>/dev/null
	echo "--- power/backlight/leds ---"
	ls /sys/class/power_supply /sys/class/backlight /sys/class/leds 2>&1
	echo "--- /dev ---"
	ls -l /dev 2>&1 | head -n 60
	echo "--- dmesg tail ---"
	dmesg 2>/dev/null | tail -n 150
} >> "$LOG" 2>&1
