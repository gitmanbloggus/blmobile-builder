# mediaplayer — BL-mobile full-screen video player (MSM72xx ADSP/MDP backend
# currently; X11/Xft UI shared with bl-music/bl-files).
CFLAGS ?= -Os
ARCHFLAGS = -march=armv6 -std=gnu99 -Wall -Wextra
BIN = mediaplayer
SRC = mediaplayer.c mp4.c vdec.c

all: $(BIN)

$(BIN): $(SRC) mp4.h vdec.h
	$(CC) $(CFLAGS) $(ARCHFLAGS) -o $@ $(SRC) -lpthread -lm

clean:
	rm -f $(BIN)

.PHONY: all clean
