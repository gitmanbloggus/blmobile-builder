# BL-mobile MediaPlayer specification

`mediaplayer` is the full-screen media surface used by blmobile applications,
including the Android compatibility layer in dalvikonblm.  It is a standalone
X11/Xft program (static-linked, matching `bl-music`/`bl-files`) with a hardware
backend for MSM72xx ADSP/MDP devices (HTC Dream/trout first) and a graceful
UI-only fallback when that hardware is absent (qemu, desktop).

## UI contract

- ThymeWM renders apps inside an offscreen X11 texture sized to the screen
  minus the status bar and enabled navigation bar.  Apps opt into covering
  that full texture by requesting fullscreen (`_NET_WM_STATE_FULLSCREEN` and
  `X-ThymeWM-Fullscreen=true` in the desktop entry).
- While a fullscreen app is active, ThymeWM reveals its own status bar and
  enabled navigation bar over the app texture for 3 seconds on a double tap
  (two taps within 400 ms and 40 px), then hides them again.  The player
  itself just requests fullscreen; it does not draw a status bar, talk to
  ThymeWM, or touch `/dev/fb0` directly.
- Video is rendered letterboxed into the app window, with optional
  90-degree rotation on portrait panels (`--rotate 0|90|180|270`, default
  auto for landscape video on a portrait display).
- Keyboard/touchscreen keys inside the player: space/Return play/pause,
  Left/Right seek +/-5 s, `q`/Escape quit.  Single tap is reserved for future
  controls.
- On input without a loaded media file the window shows the title/source and
  a short backend hint.

### Direct shared-memory surface

When `THYMEWM_MEDIA_SURFACE` is set (the Android layer launches the player
from a direct ThymeWM app), the player bypasses X11 and renders fullscreen
RGB565 frames, bitmap UI text, and a bottom progress bar into that file using
ThymeWM's `direct_surface.h` header/ring protocol.  It records its PID in
`owner_pid`, reads `THYMEWM_SCREEN_WIDTH`/`THYMEWM_SCREEN_HEIGHT` for the
panel size, handles player keys from the shared input ring (Linux keycodes:
Space/Enter/P play-pause, Left/Right seek, Q/Escape quit), honors
`close_request`, and unlinks the file on exit.  ThymeWM composites this
overlay fullscreen above the active direct Android app and restores the app
when the player exits or is closed from the shell (Back/Home).  Without this
environment variable the player uses X11/Xft as before and falls back to the
UI-less headless clock if no display exists.

## Command line

```
mediaplayer [options] [MEDIA]
  --source MEDIA        local path or http(s) URL (positional form also accepted)
  --title TEXT          title shown in the status bar (defaults to basename/source)
  --start-ms N          initial position in milliseconds (default 0)
  --paused              open prepared but do not start until a command/input
  --rotate DEG          video rotation: 0, 90, 180 or 270
  --ipc                 read line commands from stdin (see below)
  --fullscreen          accepted for compatibility; full screen is the default
  --headless            protocol/clock mode without X11 (tests, qemu, CI)
```

Metadata formats: local MP4/3GP/MOV with H.264 Baseline video and MP3 audio
(MSM72xx ADSP/MDP path).  `http://` and `https://` URLs are downloaded to a
temporary cache file with `curl` or `wget` before opening.  Without the
MSM72xx ADSP device the player still parses MP4 metadata, drives the transport
and UI, and reports the missing hardware as a status line instead of crashing.

## IPC protocol (`--ipc`)

Line-oriented, UTF-8, unbuffered stdio.  One command per line on stdin, one
event/state line per line on stdout.  Unknown commands are ignored.

Commands:

```
play
pause
stop
seek MS
volume LEFT RIGHT        # 0.0 .. 1.0 scalars
loop 0|1
quit
```

Events and state updates:

```
event prepared duration=MS width=PX height=PX
state playing|paused|stopped|completed
progress position=MS duration=MS
event prepared ...      # emitted once source metadata is known
event ended             # playback reached the end
event error code=N message=TEXT
```

The process exits with status 0 after `quit`, end of input/`WM_DELETE_WINDOW`,
or user quit.  The Android `android.media.MediaPlayer`/`VideoView` bridge
spawns `mediaplayer --ipc --paused --fullscreen --source ...` and maps Java
API calls onto these commands.

## Hardware backend

The only hardware backend currently implemented is MSM72xx (HTC Dream):
H.264 Baseline decoding on the ADSP `VIDEOTASK` into `pmem_adsp`, and MP3
audio on `/dev/msm_mp3` (`/dev/msm_snd` routing) supplied by `dream-audio`.
Frames are converted from NV21 into the X11 software surface so the player
composes normally with Xorg/ThymeWM.  Other SoCs use the UI/protocol fallback
until a backend is added; the generic entry points live in `msm_vdec`/`mp4`
and can be replaced behind the same front end.
