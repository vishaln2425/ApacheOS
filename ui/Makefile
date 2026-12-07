CC ?= arm-linux-gnueabihf-gcc
CFLAGS = -O2 -Wall -Wextra -static
LDFLAGS = -lm

all: apacheos-ui

apacheos-ui: main.c font8x8.h
	$(CC) $(CFLAGS) -o $@ main.c $(LDFLAGS)

clean:
	rm -f apacheos-ui
