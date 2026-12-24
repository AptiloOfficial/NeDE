# NeDE — Efficient Desktop Environment
# Main Makefile

PREFIX = /usr/local
LOCALEDIR = $(PREFIX)/share/locale
APPDIR = $(PREFIX)/share/applications
BINDIR = $(PREFIX)/bin
WAYLAND_SESSIONS = $(PREFIX)/share/wayland-sessions

VERSION = 0.3.1
PACKAGE = nede-$(VERSION)

all: components

components:
	@echo "=== Building NedePanel ==="
	@$(MAKE) -C panel LOCALEDIR=$(LOCALEDIR)
	@echo ""
	@echo "=== Building NeDE Desktop ==="
	@$(MAKE) -C desktop LOCALEDIR=$(LOCALEDIR)
	@echo ""
	@echo "=== Building NeDE ScreenShot ==="
	@$(MAKE) -C nedeshot LOCALEDIR=$(LOCALEDIR)
	@echo ""
	@echo "=== Building NeDE UAC ==="
	@$(MAKE) -C nedeuac LOCALEDIR=$(LOCALEDIR)
	@echo ""
	@echo "=== Preparing Launcher ==="
	@$(MAKE) -C launcher
	@echo ""
	@echo "=== Building NeDE OSD ==="
	@$(MAKE) -C nedeosd LOCALEDIR=$(LOCALEDIR) NEDE_VERSION=$(VERSION)
	@echo ""
	@echo "=== Building NeDE Terminal ==="
	@$(MAKE) -C terminal LOCALEDIR=$(LOCALEDIR) NEDE_VERSION=$(VERSION)
	@echo ""
	@echo "=== Building NeDE Settings ==="
	@$(MAKE) -C nedesettings LOCALEDIR=$(LOCALEDIR) NEDE_VERSION=$(VERSION)
	@echo ""
	@echo "=== Building translations ==="
	@$(MAKE) -C po || echo "! msgfmt (gettext) not found: translations skipped"
	@echo ""
	@echo "✓ All components built!"

install: all
	@echo ""
	@echo "=== Installing NeDE v$(VERSION) ==="
	
	install -Dm755 panel/nedepanel              $(DESTDIR)$(BINDIR)/nedepanel
	install -Dm755 desktop/nedesktop            $(DESTDIR)$(BINDIR)/nedesktop
	install -Dm755 nedeshot/nedess              $(DESTDIR)$(BINDIR)/nedess
	install -Dm755 nedeuac/nedeuac              $(DESTDIR)$(BINDIR)/nedeuac
	install -Dm755 launcher/nedelauncher        $(DESTDIR)$(BINDIR)/nedelauncher
	install -Dm755 nedeosd/nedeosd              $(DESTDIR)$(BINDIR)/nedeosd
	install -Dm755 nedesettings/nedesettings    $(DESTDIR)$(BINDIR)/nedesettings
	install -Dm755 terminal/nedeterminal        $(DESTDIR)$(BINDIR)/nedeterminal
	install -Dm755 scripts/nede-wallpaper       $(DESTDIR)$(BINDIR)/nede-wallpaper
	install -Dm644 data/applications/nedeterminal.desktop \
		$(DESTDIR)$(APPDIR)/nedeterminal.desktop
	install -Dm644 data/applications/nedesettings.desktop \
		$(DESTDIR)$(APPDIR)/nedesettings.desktop
	-$(MAKE) -C po install LOCALEDIR=$(LOCALEDIR) DESTDIR=$(DESTDIR)
	
	install -Dm644 data/wayland-sessions/nede.desktop \
		$(DESTDIR)$(WAYLAND_SESSIONS)/nede.desktop
	
	@echo ""
	@echo "✓ NeDE v$(VERSION) installed successfully!"
	@echo ""
	@echo "Next steps:"
	@echo "  1. Copy config/labwc/autostart to ~/.config/labwc/"
	@echo "  2. Copy config/pam/polkit-1 to /etc/pam.d/"
	@echo "  3. Restart LightDM or relogin"

uninstall:
	@echo "=== Uninstalling NeDE ==="
	rm -f $(DESTDIR)$(BINDIR)/nedepanel
	rm -f $(DESTDIR)$(BINDIR)/nedesktop
	rm -f $(DESTDIR)$(BINDIR)/nedess
	rm -f $(DESTDIR)$(BINDIR)/nedeuac
	rm -f $(DESTDIR)$(BINDIR)/nedelauncher
	rm -f $(DESTDIR)$(BINDIR)/nedeosd $(DESTDIR)$(BINDIR)/nedesettings
	rm -f $(DESTDIR)$(BINDIR)/nedeterminal $(DESTDIR)$(BINDIR)/nede-wallpaper
	rm -f $(DESTDIR)$(APPDIR)/nedesettings.desktop $(DESTDIR)$(APPDIR)/nedeterminal.desktop
	-$(MAKE) -C po uninstall LOCALEDIR=$(LOCALEDIR) DESTDIR=$(DESTDIR)
	rm -f $(DESTDIR)$(WAYLAND_SESSIONS)/nede.desktop
	@echo "✓ NeDE uninstalled"

clean:
	@echo "=== Cleaning ==="
	@$(MAKE) -C panel clean
	@$(MAKE) -C desktop clean
	@$(MAKE) -C nedeshot clean
	@$(MAKE) -C nedeuac clean
	@$(MAKE) -C launcher clean
	@$(MAKE) -C nedeosd clean
	@$(MAKE) -C nedesettings clean
	@$(MAKE) -C terminal clean
	@$(MAKE) -C po clean

dist: clean
	@mkdir -p dist
	@tar czf dist/$(PACKAGE).tar.gz \
		--exclude='.git' \
		--exclude='dist' \
		--exclude='*.o' \
		--exclude='panel/nedepanel' \
		--exclude='desktop/nedesktop' \
		--exclude='nedeshot/nedess' \
		--exclude='nedeosd/nedeosd' \
		--exclude='nedesettings/nedesettings' \
		--exclude='terminal/nedeterminal' \
		--exclude='po/*.mo' \
		--exclude='nedeuac/nedeuac' \
		.
	@echo "✓ Package: dist/$(PACKAGE).tar.gz"

.PHONY: all components install uninstall clean dist
