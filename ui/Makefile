CC := arm-linux-gnueabihf-gcc
CFLAGS = -O2 -Wall -Wextra -static
LDFLAGS = -lm

all: apacheos-ui

apacheos-ui: main.c stb_truetype.h font_ttf.h
	$(CC) $(CFLAGS) -o $@ main.c $(LDFLAGS)

clean:
	rm -f apacheos-ui
