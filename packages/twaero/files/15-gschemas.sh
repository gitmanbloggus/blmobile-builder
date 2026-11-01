#!/bin/sh
# rc.local.d hook: build the GSettings schema cache.
#
# GTK calls g_settings_new() internally (GtkSettings, the file chooser,
# the colour chooser) and ABORTS when the schema it asks for is not in
# gschemas.compiled. The cache cannot come from the cross build, because
# glib-compile-schemas is a target binary the build host cannot run, so
# it is built here once on the device.
#
# Staleness is decided on schema CONTENT, not mtimes: this board has no
# RTC and boots with the clock in the past, so every packaged .xml looks
# newer than a cache the device just wrote, and an mtime test rebuilds on
# every boot forever.
#
# This ships with twaero because twaero is the only GTK3 program in the
# image; it belongs to gtk3 proper and should move there if another GTK3
# package ever appears.
D=/usr/share/glib-2.0/schemas
SIG=/var/lib/gschemas.sig
[ -d "$D" ] || exit 0
command -v glib-compile-schemas >/dev/null 2>&1 || {
	echo "gschemas: no glib-compile-schemas" > /tmp/gschemas.status
	exit 0
}
cur="$(cat "$D"/*.xml 2>/dev/null | md5sum | cut -d' ' -f1)"
old=""
[ -f "$SIG" ] && old="$(cat "$SIG" 2>/dev/null)"
if [ -f "$D/gschemas.compiled" ] && [ -n "$cur" ] && [ "$cur" = "$old" ]; then
	echo "gschemas: cache current" > /tmp/gschemas.status
	exit 0
fi
if glib-compile-schemas "$D" 2>/tmp/gschemas.err; then
	mkdir -p "$(dirname "$SIG")"
	printf '%s\n' "$cur" > "$SIG"
	echo "gschemas: compiled" > /tmp/gschemas.status
else
	echo "gschemas: FAILED $(head -c 120 /tmp/gschemas.err 2>/dev/null)" > /tmp/gschemas.status
fi
