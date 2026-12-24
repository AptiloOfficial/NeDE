CC = gcc
LOCALEDIR ?= /usr/local/share/locale
NEDE_VERSION ?= 0.3.1
CFLAGS = -Wall -Wextra -O2 -std=c99 -D_GNU_SOURCE -DLOCALEDIR=\"$(LOCALEDIR)\" -DNEDE_VERSION=\"$(NEDE_VERSION)\" \
         $(shell pkg-config --cflags gtk+-3.0)
LIBS = $(shell pkg-config --libs gtk+-3.0)

nedesettings: settings.c backend.h netpages.h ../common/nede-common.h ../common/nede-json.h ../common/nede-term.h ../common/nede-update.h ../common/nede-theme.h ../common/nede-rcxml.h
	$(CC) $(CFLAGS) -o $@ settings.c $(LIBS)

clean:
	rm -f nedesettings

.PHONY: clean
