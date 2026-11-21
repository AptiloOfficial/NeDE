NeDE v0.1.2: What’s Fixed and What to Know

Summary of changes in panel.c, install.sh, desktop.c, nedeuac.c, and nedelauncher. All code was written and verified only by text: it was not compiled or run against real GTK, polkit, and NetworkManager.

panel.c
Fixed

Memory leak: a new CSS provider was added to the screen every time a popup opened. Now CSS is loaded once, and popup styles are bound to a class rather than repainting the panel itself.

The indicator button selector was broken (.indicator-button instead of #indicator-button).

Application sorting compared pointers rather than names. This dead code was removed along with load_applications, app_list, and get_theme.

A shell was spawned once a second for wlrctl, and periodically for amixer and nmcli as well. Now everything runs asynchronously via GSubprocess without a shell, and the window list is rebuilt only when it changes.

An English locale is forced for commands; otherwise output parsing broke on Russian / Cyrillic systems.

Added

Wi-Fi via nmcli: list, connect (password is entered directly in the popup), disconnect, rescan, toggle switch.

Battery via sysfs: percentage, time remaining, wear, cycles, power profiles (if powerprofilesctl is available), notification at 15%.

Audio via pactl: slider, mute, device list, scroll wheel and middle-click on the indicator.

SVG icons instead of text, window icons pulled from .desktop files, and popups converted into layer-shell windows.

What to know

The Wi-Fi password is passed as an argument to nmcli, so it is visible in ps for a couple of seconds. Hidden networks and 802.1X are not supported.

Requires nmcli, pactl, wlrctl, librsvg (SVG loader), and gtk-layer-shell version 0.6 or newer.

wlrctl runs with WAYLAND_DISPLAY=wayland-0, as in the original. The value can be overridden via NEDEPANEL_WL_DISPLAY.

Building requires gio-unix-2.0 (for window icons).

install.sh
Fixed

The installer did not install the compositor’s runtime libraries. Now ldd runs after installing the bundle, and missing libraries (libwlroots-0.18, librsvg2-2, libsfdo-basedir, etc.) are matched and installed automatically: via a lookup table, apt-file, or Debian naming rules. Package names are verified via apt-cache.

The necompositor wrapper had an incorrect path to the bundle libraries (/usr/local/lib/lib).

If the compositor still fails to start, the session falls back to labwc instead of a black screen.

Directories under /usr/local/share/... are created before copying.

Added pulseaudio-utils, libnotify-bin, and librsvg2-common for the new panel, and libgtk-layer-shell0 and gir1.2-gtklayershell-0.1 for the launcher.

What to know

Automatic package selection works only on Debian-based systems. On other distributions, the script will only show what is missing.

The names libsfdo-desktop0 and libsfdo-icon0 were chosen by analogy. If they are not in the repository, they are simply skipped.

The logic was tested only against stubs for ldd, apt-cache, and sudo; a full installation was not run.

power-profiles-daemon is intentionally not installed because it conflicts with tlp.

desktop.c
Memory

By default, the window matches the size of the icon grid rather than the entire screen (the main win).

Trash icon comes from the theme instead of an emoji, so the emoji font is not loaded.

Icons are decoded directly to the target size.

Accessibility bridge and GL are disabled, the allocator is configured, and malloc_trim is called.

Bugs

Leak of the exec string.

Zombie processes from fork() without wait().

system() blocked the desktop while the file manager was open.

Random ordering due to strcmp on pointers.

Names were truncated by bytes, breaking UTF-8.

What to know

The default mode is compact: the right-click menu works only over the grid area. ndesktop --fullscreen restores the old view (edit autostart).

Added auto-refresh via inotify. F5 and Delete handlers were removed because they did not work due to lack of keyboard focus.

"Create folder" creates folders, though they are not displayed (same as before).

Checking the effect: grep -E 'Rss|Pss' /proc/$(pgrep -x nedesktop)/smaps_rollup. Specific megabytes cannot be promised.

nedeuac.c
Why login didn't work

The agent replied to polkit immediately, before a password was entered, and polkit treated that as a rejection. Now the response is sent only after authentication completes.

After an incorrect password, the session was exhausted and not recreated.

It picked the first entry from the identities list (often root). Now the current user is selected by default, and a list appears when multiple options exist.

Other

Security: removed the debug log /tmp/nedeuac-debug.log where the authorization cookie was written. You should delete any old file: rm -f /tmp/nedeuac-debug.log.

Memory: GTK starts only on the first request, the window is created and destroyed for each request, and emojis were removed.

If it still prompts only for root, run NEDEUAC_DEBUG=1 nedeuac: it will show who polkit is offering. In that case, the issue is in the polkit rules (sudo group and addAdminRule).

A concurrent second request is rejected. Esc works as Cancel.

nedelauncher
Layer-shell was in the script, but didn't work from Lua: the library must be loaded before libwayland-client. Now the script restarts itself once with LD_PRELOAD and then removes it from the environment so launched applications (especially GTK4) do not inherit it.

If the typelib is missing, the launcher does not crash; it runs as a regular window and prints a hint.

Placement: OVERLAY layer, exclusive zone -1, explicit offset from the panel (previously there was a double gap).

Keyboard is now exclusive, meaning you can start typing right away. For the previous behavior, set keyboard = "on_demand" in CONFIG.

If layer-shell does not work, run nedelauncher from a terminal and inspect the output.
