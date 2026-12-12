# Translations (gettext). Add a language: create <code>.po (copy nede.pot or
# run `make update-po`), add the code to LINGUAS here and to NEDE_LANGS in
# common/nede-common.h.
LINGUAS = ru uk de zh_CN
LOCALEDIR ?= /usr/local/share/locale
MSGFMT ?= msgfmt
SOURCES = ../nedesettings/settings.c ../nedeosd/osd.c ../common/nede-common.h \
          ../nedesettings/netpages.h ../panel/panel.c ../desktop/desktop.c ../terminal/terminal.c ../common/nede-term.h ../nedeuac/nedeuac.c ../nedeshot/nedeshot.c

all: $(addsuffix .mo,$(LINGUAS))

%.mo: %.po
	$(MSGFMT) --check -o $@ $<

install: all
	for l in $(LINGUAS); do \
	  install -Dm644 $$l.mo $(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/nede.mo; \
	done

uninstall:
	for l in $(LINGUAS); do rm -f $(DESTDIR)$(LOCALEDIR)/$$l/LC_MESSAGES/nede.mo; done

# Regenerate the template from the sources, then merge into every .po
update-pot:
	xgettext --from-code=UTF-8 --language=C --keyword=_ --keyword=N_ \
	  --package-name=NeDE -o nede.pot $(SOURCES)
	xgettext --from-code=UTF-8 --language=Lua --keyword=tr -j \
	  -o nede.pot ../launcher/nedelauncher

update-po: update-pot
	for l in $(LINGUAS); do msgmerge --update --backup=none $$l.po nede.pot; done

clean:
	rm -f *.mo

.PHONY: all install uninstall update-pot update-po clean
