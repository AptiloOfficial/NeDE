CC = gcc
LOCALEDIR ?= /usr/local/share/locale
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\" \
         -Wno-format-truncation
LIBS = `pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0`
TARGET = nedesktop
SOURCES = desktop.c

all: $(TARGET)

$(TARGET): $(SOURCES) ../common/nede-common.h
	$(CC) $(CFLAGS) -o $(TARGET) $(SOURCES) $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
