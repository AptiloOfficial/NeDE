CC = gcc
LOCALEDIR ?= /usr/local/share/locale
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\" \
         $(shell pkg-config --cflags gtk+-3.0 gtk-layer-shell-0)
LIBS = $(shell pkg-config --libs gtk+-3.0 gtk-layer-shell-0)

nedeosd: osd.c ../common/nede-common.h
	$(CC) $(CFLAGS) -o $@ osd.c $(LIBS)

clean:
	rm -f nedeosd

.PHONY: clean
