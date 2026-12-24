 ![NeDE in Ryzen 7](screenshots/screenshot_2026-10-08_10-04-02.png)

# NeDE - Nede Efficient Desktop Enviroment 

NeDE - Light DE for Linux/Unix systems in **Wayland**

**What is NeDE?**

NeDE is a lightweight Wayland desktop environment built on our own NeCompositor. Written in C, GTK3, and LuaLGI, NeDE is a great alternative if you want to switch from heavier DEs.

* **nedepanel** - C, GTK3 (~45 MB RAM)
* **nedesktop** - C, GTK3 (~20 MB RAM)
* **nedeuac** - C, GTK3 + Polkit + PAM (~25 MB RAM)
* **nedess** - C, GTK3
* **nedelauncher** - LuaLGI
* **NePad** - LuaLGI
* **NeCompositor** - C, labwc, wlroots (~70 MB RAM)

---

**System Requirements**

Example, NeDE in old Intel Celeron: 
<img width="1366" height="768" alt="screenshot_2026-04-14_01-07-34" src="https://github.com/user-attachments/assets/3654b3d6-0c99-44d4-96af-435675c163e8" />

* **CPU:** 1 GHz
* **RAM:** 512 MB *(note: 512 MB won't be enough for web browsing)*
* **GPU:** Any card supporting Wayland (nearly all modern GPUs)
* **Storage:** ~2 GB of free space


---
FAQ:

**Is this project stable?**
No, NeDE has not been officially released yet (current version is 0.2.7b) and may contain bugs. 
However, NeDE can be usable if you are familiar with Linux and the terminal (bash).

**What's about X11 support?**
NeDE is Wayland enviroment, NeDE desktop environment does not support the X11 protocol. This is because X11 is considered obsolete, and the NeDE architecture is built from the ground up around its own modern compositor—NeCompositor.
However, the project is open-source; if you require X11 support, you are free to fork the repository and modify the source code to adapt it accordingly.


## Building NeCompositor

NeCompositor is labwc (renamed). `./scripts/build-necompositor.sh` builds wlroots 0.20.1 and labwc 0.20.3
and puts the result into `compositor/`; then run `./install.sh`. Needs libinput >= 1.26 and wayland-protocols >= 1.39
NeCompositor-specific changes live as patches in `compositor/patches/` (e.g. the built-in desktop menu) and are applied on top of labwc during the build; see `--help` for `--patches=DIR`.

## Minimal systems, containers and ARM64

- `install.sh` runs on systems that only have BusyBox `sh` (Alpine): it re-runs itself with `bash`, or tells you to `apk add bash`.
- As root it needs no `sudo`; as a normal user it uses `sudo`, or `doas` if that is what the system has.
- The NeCompositor binary in the archive is x86_64 / glibc. The installer test-runs it first; if it does not start
  (ARM64, musl, old glibc) it offers to build NeCompositor for your system. The build installs the packages it needs
  (`apt`, `apk`, `dnf`, `pacman` or `zypper`) and works with BusyBox tools. The same thing by hand:
  `./scripts/build-necompositor.sh --install-deps`, then `./install.sh`.

## Terminal, panel, desktop and wallpaper

`nedeterminal` (Win+Enter) reads `[Terminal]` from `~/.config/nede/nede.conf`; the panel reads `[Panel]`,
the desktop and `nede-wallpaper` read `[Desktop]`. All of it is edited in
**NeDE Settings → Appearance and personalization**.
## NeDE Settings, NeDE OSD and languages

Run `nedesettings` (or find "NeDE Settings" in the launcher). Config files:
`~/.config/nede/nede.conf` (language, OSD), `~/.config/<compositor>/themerc-override`
and `environment` (colours, keyboard layouts; `<compositor>` is `necompositor` or `labwc`).

`nedeosd` has no daemon: bind it to the media keys (already done in
`config/labwc/rc.xml`): `nedeosd volume-up|volume-down|volume-mute|mic-mute|brightness-up|brightness-down`,
or show a custom popup: `nedeosd show --icon NAME --value 60 --text "..."`.

**Adding a language:** `cp po/nede.pot po/<code>.po`, translate, add `<code>` to `LINGUAS`
in `po/Makefile` and to `NEDE_LANGS` in `common/nede-common.h`. Mark new strings in code
with `_("...")` and run `make -C po update-po`.
