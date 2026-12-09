CC := arm-linux-gnueabihf-gcc
CFLAGS = -O2 -Wall -Wextra -static
LDFLAGS = -lm

all: apacheos-ui

apacheos-ui: main.c stb_truetype.h font_ttf.h icons.h assets.h
	$(CC) $(CFLAGS) -o $@ main.c $(LDFLAGS)

preview: main.c mac_preview.m stb_truetype.h font_ttf.h icons.h assets.h
	clang -O2 -Wall -Wextra -fobjc-arc -framework Cocoa -framework QuartzCore -I. -o apacheos-preview main.c mac_preview.m -lm

clean:
	rm -f apacheos-ui apacheos-preview
