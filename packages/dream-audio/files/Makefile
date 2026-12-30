# HTC Dream (trout) ADSP/MDP media tools for blmobile.
# dream-audio package (all/install): dream-route (route.c), dream-acoustic
#   (acoustic-load.c + hgl Bionic loader), dream-mp3 (adsp-mp3.c),
#   dream-tone (pcm-out.c), rc.local.d hook 30-audio.sh.
# dream-media package (media/install-media): dream-play (MP4 player),
#   dream-vdec (raw .264 decoder), built on vdec.c, disp.c, mp4.c.
# Not packaged: mdp-blit.c (MDP probe), vdec-replay.c (trace replay, RE).
CROSS ?= ../../blmobile/toolchain/prefix/gcc-4.9-musl-armv5te/bin/arm-linux-musleabi-
ifeq ($(origin CC),default)
CC = $(CROSS)gcc
endif
CFLAGS ?= -Os
ARCHFLAGS = -march=armv6 -std=gnu11 -Wall -Wextra -static -s
# In-repo builds take the loader from ../hgl; the blmobile package copy
# ships loader.c/shim.c/*.h next to acoustic-load.c (HGL=.).
HGL ?= ../hgl
BINS = dream-route dream-acoustic dream-mp3 dream-tone
MEDIA_BINS = dream-play dream-vdec
MEDIA_LIB = vdec.c disp.c

all: $(BINS)

dream-route: route.c
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ $<
dream-mp3: adsp-mp3.c
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ $<
dream-tone: pcm-out.c
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ $< -lm
dream-acoustic: acoustic-load.c $(HGL)/loader.c $(HGL)/shim.c
	$(CC) $(CFLAGS) $(ARCHFLAGS) -I$(HGL) -o $@ acoustic-load.c $(HGL)/loader.c $(HGL)/shim.c -lpthread -lm -lgcc -lgcc_eh

media: $(MEDIA_BINS)

dream-play: dream-play.c mp4.c $(MEDIA_LIB) vdec.h disp.h mp4.h
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ dream-play.c mp4.c $(MEDIA_LIB) -lpthread -lm
dream-vdec: vdec-h264.c $(MEDIA_LIB) vdec.h disp.h
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ vdec-h264.c $(MEDIA_LIB)

install-media: media
	install -Dm755 dream-play $(DESTDIR)/usr/bin/dream-play
	install -Dm755 dream-vdec $(DESTDIR)/usr/bin/dream-vdec

install: all
	install -Dm755 dream-route $(DESTDIR)/usr/bin/dream-route
	install -Dm755 dream-acoustic $(DESTDIR)/usr/bin/dream-acoustic
	install -Dm755 dream-mp3 $(DESTDIR)/usr/bin/dream-mp3
	install -Dm755 dream-tone $(DESTDIR)/usr/bin/dream-tone
	install -Dm755 30-audio.sh $(DESTDIR)/etc/rc.local.d/30-audio.sh

clean:
	rm -f $(BINS) $(MEDIA_BINS)
.PHONY: all install media install-media clean
