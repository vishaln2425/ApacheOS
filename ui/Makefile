CC := arm-linux-gnueabihf-gcc
CFLAGS = -O2 -Wall -Wextra -static
LDFLAGS = -lm

all: apacheos-ui

apacheos-ui: main.c car3d.c car3d.h stb_truetype.h font_roboto.h assets.h
	$(CC) $(CFLAGS) -o $@ main.c car3d.c $(LDFLAGS)

preview: main.c car3d.c car3d.h mac_preview.m stb_truetype.h font_roboto.h assets.h
	clang -O2 -Wall -Wextra -fobjc-arc -framework Cocoa -framework QuartzCore -framework OpenGL -I. -o apacheos-preview main.c car3d.c mac_preview.m -lm

clean:
	rm -f apacheos-ui apacheos-preview
