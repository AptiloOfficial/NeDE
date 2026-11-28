CC = gcc
LOCALEDIR ?= /usr/local/share/locale
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\" \
         $(shell pkg-config --cflags gtk+-3.0)
LIBS = $(shell pkg-config --libs gtk+-3.0)

nedesettings: settings.c ../common/nede-common.h
	$(CC) $(CFLAGS) -o $@ settings.c $(LIBS)

clean:
	rm -f nedesettings

.PHONY: clean
