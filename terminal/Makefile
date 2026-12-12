CC = gcc
LOCALEDIR ?= /usr/local/share/locale
NEDE_VERSION ?= 0.3.0
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\" -DNEDE_VERSION=\"$(NEDE_VERSION)\" \
         $(shell pkg-config --cflags gtk+-3.0 vte-2.91)
LIBS = $(shell pkg-config --libs gtk+-3.0 vte-2.91)
TARGET = nedeterminal

all: $(TARGET)

$(TARGET): terminal.c ../common/nede-common.h ../common/nede-term.h
	$(CC) $(CFLAGS) -o $@ terminal.c $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
