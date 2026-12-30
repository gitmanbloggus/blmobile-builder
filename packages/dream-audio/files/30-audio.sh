#!/bin/sh
# rc.local.d hook from dream-audio: bring up HTC Dream (trout) audio.
# 1. Upload HTC's codec acoustic tables to the ARM9, but only if the user
#    has copied them from their own ROM (proprietary, not packaged):
#      /system/lib/libhtc_acoustic.so
#      /system/etc/AudioPara4.csv  (+ AudioFilter.csv, AudioPreProcess.csv)
# 2. Route output like stock Android (speaker, ear_mute=1, volume 5).
# Result goes to /tmp/audio.status and /var/log/audio-boot.log.
LOG=/var/log/audio-boot.log
mkdir -p /var/log
al() { echo "$*" >> "$LOG"; echo "$*" > /tmp/audio.status; }
grep -qi "hardware.*:.*trout" /proc/cpuinfo 2>/dev/null || { al "skipped:no-trout"; exit 0; }
[ -e /dev/msm_snd ] || { al "skipped:no-msm_snd"; exit 0; }
# Android's ueventd puts ADSP task nodes under /dev/adsp/; devtmpfs names
# them /dev/<TASK>. Link them so the stock blobs (libOmx*, libmm-adspsvc)
# find /dev/adsp/VIDEOTASK etc.
if [ -d /sys/class/adsp ]; then
	mkdir -p /dev/adsp
	for t in /sys/class/adsp/*; do
		n=${t##*/}
		[ -e "/dev/$n" ] && [ ! -e "/dev/adsp/$n" ] && ln -s "../$n" "/dev/adsp/$n"
	done
fi
st=""
if [ -f /system/lib/libhtc_acoustic.so ] && [ -f /system/etc/AudioPara4.csv ]; then
	if timeout 20 /usr/bin/dream-acoustic >>"$LOG" 2>&1; then
		st="acoustic:ok"
	else
		st="acoustic:failed"
	fi
else
	st="acoustic:absent"
fi
if /usr/bin/dream-route -b speaker 5 >>"$LOG" 2>&1; then
	al "$st route:speaker"
else
	al "$st route:failed"
fi
