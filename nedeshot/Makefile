CC = gcc
LOCALEDIR ?= /usr/local/share/locale
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\"
LIBS = `pkg-config --cflags --libs gtk+-3.0`
TARGET = nedess
SOURCES = nedeshot.c

all: $(TARGET)

$(TARGET): $(SOURCES) ../common/nede-common.h
	$(CC) $(CFLAGS) -o $(TARGET) $(SOURCES) $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
