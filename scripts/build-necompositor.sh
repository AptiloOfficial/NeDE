#!/bin/bash
# NeDE - сборка NeCompositor из исходников labwc + wlroots и упаковка в compositor/
#
# NeCompositor - это labwc с переименованием (каталог конфигов ~/.config/necompositor,
# переменные NECO_*, XDG_CURRENT_DESKTOP=necompositor:wlroots, ...). Скрипт:
#   1) собирает wlroots $WLROOTS_VERSION в локальный каталог (в систему ничего не ставится);
#   2) берёт labwc $LABWC_VERSION, применяет переименование и патчи из compositor/patches/;
#   3) собирает бинарник и кладёт его вместе с libwlroots в ./compositor (bin/, lib/).
# После этого ./install.sh ставит новый композитор как обычно.
#
# Использование:
#   ./scripts/build-necompositor.sh [параметры]
#
#   --labwc-version=X.Y.Z   версия labwc (по умолчанию $LABWC_VERSION)
#   --wlroots-version=X.Y.Z версия wlroots (по умолчанию $WLROOTS_VERSION)
#   --patches=DIR           дополнительно применить *.patch из DIR (после compositor/patches/,
#                           которые применяются всегда), например `git format-patch` ваших коммитов
#   --labwc-src=DIR         взять готовый исходник (например, ребейзнутый форк);
#                           клонирование и автоматическое переименование пропускаются
#   --system-wlroots        не собирать wlroots, если в системе есть wlroots-0.20 >= 0.20.1
#   --no-system-libs        не класть в бандл libwayland-*/libdrm (как в 0.1.0 по умолчанию кладём)
#   --install-deps          сначала доустановить пакеты для сборки (apt, apk, dnf, pacman, zypper;
#                           нужен root или sudo/doas; имена пакетов - по возможности, лишнее пропускается)
#   --workdir=DIR           каталог сборки (по умолчанию ./build-necompositor)
#   --jobs=N                число параллельных задач
#   --keep                  не удалять каталог сборки
#   --help
#
# Нужны: git, meson, ninja, pkg-config, gcc/clang и dev-пакеты (см. проверку ниже).
# Для Debian/Ubuntu примерно:
#   sudo apt install build-essential git meson ninja-build pkg-config \
#     libwayland-dev wayland-protocols libdrm-dev libinput-dev libxkbcommon-dev \
#     libpixman-1-dev libseat-dev libudev-dev hwdata libdisplay-info-dev \
#     libxml2-dev libglib2.0-dev libcairo2-dev libpango1.0-dev libpng-dev \
#     librsvg2-dev libxcb-ewmh-dev libxcb-icccm4-dev libegl-dev libgles-dev \
#     libffi-dev libexpat1-dev libgbm-dev libvulkan-dev glslang-tools libxcb-composite0-dev \
#     libxcb-render-util0-dev libxcb-xinput-dev libxcb-res0-dev libxcb-dri3-dev \
#     libxcb-present-dev libxcb-xfixes0-dev libxcb-errors-dev xwayland
# Если системные wayland / wayland-protocols / pixman старее, чем просит wlroots, скрипт соберёт нужные
# версии сам (в локальный каталог, в систему ничего не ставится) и положит libwayland (и libpixman) в бандл.
# (точный список подскажет meson, если чего-то не хватит)

set -euo pipefail
trap 'printf "\033[1;31m[x]\033[0m Скрипт остановился на строке %s\n" "$LINENO" >&2' ERR

LABWC_VERSION="0.20.3"
WLROOTS_VERSION="0.20.1"     # labwc 0.20.x требует wlroots >= 0.20.1, < 0.21
NECO_VERSION="0.2.0"         # версия NeCompositor (то, что пишется в compositor/VERSION)

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
OUT_DIR="$ROOT_DIR/compositor"
WORKDIR="$ROOT_DIR/build-necompositor"
PATCHES_DIR=""
LABWC_SRC=""
USE_SYSTEM_WLROOTS=0
BUNDLE_SYSTEM_LIBS=1
WORKDIR_SET=0
INSTALL_DEPS=0
KEEP=0
JOBS="$(nproc 2>/dev/null || echo 2)"

# Абсолютный путь без readlink -m (его нет в BusyBox): нормализация не нужна, достаточно префикса
abspath() {
    case "$1" in
        /*) printf '%s\n' "$1" ;;
        *)  printf '%s/%s\n' "$PWD" "$1" ;;
    esac
}

for arg in "$@"; do
    case "$arg" in
        --labwc-version=*)   LABWC_VERSION="${arg#*=}" ;;
        --wlroots-version=*) WLROOTS_VERSION="${arg#*=}" ;;
        --install-deps)      INSTALL_DEPS=1 ;;
        --patches=*)         PATCHES_DIR="$(readlink -f "${arg#*=}")" ;;
        --labwc-src=*)       LABWC_SRC="$(readlink -f "${arg#*=}")" ;;
        --system-wlroots)    USE_SYSTEM_WLROOTS=1 ;;
        --no-system-libs)    BUNDLE_SYSTEM_LIBS=0 ;;
        --workdir=*)         WORKDIR="$(abspath "${arg#*=}")"; WORKDIR_SET=1 ;;
        --jobs=*)            JOBS="${arg#*=}" ;;
        --keep)              KEEP=1 ;;
        --help|-h)           sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Неизвестный параметр: $arg (см. --help)" >&2; exit 2 ;;
    esac
done

info() { printf '\033[1;34m[*]\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m[+]\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m[!]\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m[x]\033[0m %s\n' "$*" >&2; exit 1; }

# pkg-config/meson ломаются на путях с не-ASCII символами (например, ~/Загрузки):
# "UnicodeDecodeError ... Unhandled python exception". Поэтому собираем только в ASCII-пути.
is_ascii() { ! printf '%s' "$1" | LC_ALL=C grep -q '[^ -~]'; }

pick_workdir() {
    is_ascii "$WORKDIR" && return 0
    if [ "$WORKDIR_SET" = 1 ]; then
        die "Каталог сборки содержит не-ASCII символы ($WORKDIR) - meson/pkg-config на таких путях падают. Укажите другой --workdir"
    fi
    local alt="${XDG_CACHE_HOME:-$HOME/.cache}/necompositor-build"
    is_ascii "$alt" || alt="/tmp/necompositor-build-$(id -u)"
    warn "В пути проекта есть не-ASCII символы, собираю в $alt"
    WORKDIR="$alt"
}

ver_ge() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" = "$2" ]; }  # ver_ge A B: A >= B

# quiet CMD...: выполняет команду, вывод пишет в $WORKDIR/build.log; при ошибке показывает его хвост
quiet() {
    local log="$WORKDIR/build.log"
    mkdir -p "$WORKDIR"
    if ! "$@" >>"$log" 2>&1; then
        echo "------ последние строки лога ------" >&2
        tail -n 40 "$log" >&2
        echo "-----------------------------------" >&2
        die "Не удалась команда: $*  (полный лог: $log)"
    fi
}

BUILT_WAYLAND=0
BUILT_PIXMAN=0

# req_ver DIR MODULE: наибольшая версия из dependency('MODULE', version: '>=X') в meson.build
req_ver() {
    grep -rhE "dependency\('$2'[^)]*version" "$1" --include=meson.build 2>/dev/null \
        | grep -oE "[0-9]+(\.[0-9]+)+" | sort -V | tail -1 || true
}

# Примечание: в Debian/Ubuntu meson по умолчанию не скачивает подпроекты, поэтому ниже явно
# указан --wrap-mode=default (нужен для libsfdo из labwc).

# build_dep NAME REPO TAG STAGE [опции meson...]: клонирует, собирает и ставит в STAGE
build_dep() {
    local name="$1" repo="$2" tag="$3" stage="$4"; shift 4
    local dir="$WORKDIR/src-$name"
    info "Сборка $name $tag (системная версия старее, чем нужно wlroots)"
    rm -rf "$dir"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$repo" "$dir" \
        || die "Не удалось скачать $name $tag ($repo)"
    # если какая-то из дополнительных опций не подошла этой версии, пробуем без них
    if ! meson setup "$dir/build" "$dir" --prefix="$stage" --libdir=lib --buildtype=release "$@" \
            >>"$WORKDIR/build.log" 2>&1; then
        warn "$name: опции $* не подошли, повторяю без них"
        quiet meson setup --wipe "$dir/build" "$dir" --prefix="$stage" --libdir=lib --buildtype=release
    fi
    quiet meson compile -C "$dir/build" -j "$JOBS"
    quiet meson install -C "$dir/build"
}

# Остальные зависимости wlroots: только предупреждаем о слишком старых (часть из них необязательна)
check_meson_deps() {
    local d="$1" name ver have list
    list="$(mktemp)"
    # во временный файл, а не `done < <(...)`: подстановки процессов нет там, где не смонтирован /dev/fd (proot, chroot)
    grep -rhoE "dependency\('[a-zA-Z0-9_.+-]+'[^)]*version: *'>=?[0-9.]+'" "$d" --include=meson.build 2>/dev/null \
        | sed -E "s/dependency\('([^']+)'.*'>=?([0-9.]+)'.*/\1 \2/" | sort -u > "$list" || true
    while read -r name ver; do
        case "$name" in wayland-server|wayland-protocols|wlroots*|pixman-1) continue ;; esac
        have="$(pkg-config --modversion "$name" 2>/dev/null)" || continue
        ver_ge "$have" "$ver" || warn "$name $have старее требуемой $ver (если она обязательна, meson остановится)"
    done < "$list"
    rm -f "$list"
}

# ---------- установка пакетов для сборки ----------
# Команда от root: напрямую (root / минимальные контейнеры без sudo), через sudo или doas
as_root() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    elif command -v doas >/dev/null 2>&1; then
        doas "$@"
    else
        die "Для установки пакетов нужен root: запустите от root или установите sudo/doas"
    fi
}

detect_pm() {
    local pm
    for pm in apt-get apk dnf pacman zypper; do
        if command -v "$pm" >/dev/null 2>&1; then echo "$pm"; return 0; fi
    done
    return 1
}

# Ставит пакеты разом; если не вышло (в этом дистрибутиве нет какого-то имени), по одному,
# а недоступные только перечисляет: такой список лишь подсказка, настоящие требования проверит meson.
pm_install() {
    local failed=() p
    if ! as_root "${PM_INSTALL[@]}" "$@"; then
        warn "Пакеты не встали разом, пробую по одному"
        for p in "$@"; do
            as_root "${PM_INSTALL[@]}" "$p" >/dev/null 2>&1 || failed+=("$p")
        done
    fi
    [ ${#failed[@]} -eq 0 ] || warn "Не нашлись в этой системе (если они нужны, meson скажет): ${failed[*]}"
}

install_build_deps() {
    local pm pkgs
    pm="$(detect_pm)" || die "Не удалось определить менеджер пакетов: поставьте зависимости вручную (список в начале скрипта)"
    info "Установка пакетов для сборки ($pm)"
    case "$pm" in
        apt-get)
            PM_INSTALL=(apt-get install -y --no-install-recommends)
            as_root apt-get update || warn "apt-get update не удался, продолжаю"
            pkgs=(build-essential git meson ninja-build pkg-config bison libwayland-dev wayland-protocols
                libdrm-dev libinput-dev libxkbcommon-dev libpixman-1-dev libseat-dev libudev-dev hwdata
                libdisplay-info-dev libxml2-dev libglib2.0-dev libcairo2-dev libpango1.0-dev libpng-dev
                librsvg2-dev libxcb-ewmh-dev libxcb-icccm4-dev libegl-dev libgles-dev libffi-dev libexpat1-dev
                libgbm-dev libvulkan-dev glslang-tools libxcb-composite0-dev libxcb-render-util0-dev
                libxcb-xinput-dev libxcb-res0-dev libxcb-dri3-dev libxcb-present-dev libxcb-xfixes0-dev
                libxcb-errors-dev xwayland) ;;
        apk)
            PM_INSTALL=(apk add)
            as_root apk update || warn "apk update не удался, продолжаю"
            # где имя пакета зависит от версии Alpine, указаны оба варианта: ненайденный просто пропускается
            pkgs=(build-base git meson samurai ninja pkgconf bison linux-headers bash coreutils sed grep findutils
                wayland-dev wayland-protocols libdrm-dev libinput-dev libxkbcommon-dev pixman-dev
                libseat-dev seatd-dev eudev-dev hwdata hwdata-dev libdisplay-info-dev libxml2-dev glib-dev
                cairo-dev pango-dev libpng-dev librsvg-dev xcb-util-wm-dev xcb-util-renderutil-dev
                xcb-util-errors-dev mesa-dev vulkan-loader-dev glslang libffi-dev expat-dev xwayland) ;;
        dnf)
            PM_INSTALL=(dnf install -y)
            pkgs=(gcc git meson ninja-build pkgconf-pkg-config bison wayland-devel wayland-protocols-devel
                libdrm-devel libinput-devel libxkbcommon-devel pixman-devel libseat-devel systemd-devel hwdata
                libdisplay-info-devel libxml2-devel glib2-devel cairo-devel pango-devel libpng-devel
                librsvg2-devel xcb-util-wm-devel xcb-util-renderutil-devel xcb-util-errors-devel
                mesa-libEGL-devel mesa-libgbm-devel vulkan-headers glslang libffi-devel expat-devel
                xorg-x11-server-Xwayland) ;;
        pacman)
            PM_INSTALL=(pacman -S --needed --noconfirm)
            pkgs=(base-devel git meson ninja pkgconf bison wayland wayland-protocols libdrm libinput
                libxkbcommon pixman seatd libxml2 glib2 cairo pango libpng librsvg libdisplay-info hwdata
                xorg-xwayland vulkan-headers glslang libxcb xcb-util-wm xcb-util-renderutil xcb-util-errors
                libffi expat mesa) ;;
        zypper)
            PM_INSTALL=(zypper install -y)
            pkgs=(gcc git meson ninja pkgconf bison wayland-devel wayland-protocols-devel libdrm-devel
                libinput-devel libxkbcommon-devel libpixman-1-0-devel libseat-devel libudev-devel hwdata
                libdisplay-info-devel libxml2-devel glib2-devel cairo-devel pango-devel libpng16-devel
                librsvg-devel xcb-util-wm-devel xcb-util-renderutil-devel xcb-util-errors-devel
                Mesa-libEGL-devel libgbm-devel vulkan-headers glslang-devel libffi-devel libexpat-devel
                xwayland) ;;
    esac
    pm_install "${pkgs[@]}"
}

# ---------- проверка инструментов и библиотек ----------
check_tools() {
    local t miss=()
    for t in git meson ninja pkg-config cc awk sed grep xargs install strip ldd sort mktemp; do
        command -v "$t" >/dev/null 2>&1 || miss+=("$t")
    done
    [ ${#miss[@]} -eq 0 ] || die "Не найдены программы: ${miss[*]}  (поставить всё нужное: $0 --install-deps)"
}

# pkg_need MODULE MINVER
check_pkgs() {
    local bad=0 spec mod min have
    # то, что нужно labwc 0.20.x (см. его meson.build) и wlroots.
    # wayland и wayland-protocols здесь не проверяем: если системные старее, чем просит wlroots, соберём свои.
    for spec in "libinput 1.26" \
                "xkbcommon 0" "libdrm 0" "pixman-1 0" "libxml-2.0 0" "glib-2.0 0" \
                "cairo 0" "pangocairo 0" "libpng 0" "libseat 0" "libudev 0"; do
        mod="${spec% *}"; min="${spec#* }"
        if ! have="$(pkg-config --modversion "$mod" 2>/dev/null)"; then
            warn "Нет dev-пакета: $mod"; bad=1; continue
        fi
        if [ "$min" != 0 ] && ! ver_ge "$have" "$min"; then
            warn "$mod $have слишком старый, нужно >= $min"; bad=1
        fi
    done
    [ $bad -eq 0 ] || die "Установите недостающее (список пакетов в начале этого скрипта или $0 --install-deps) и запустите снова."
}

# ---------- переименование labwc -> necompositor ----------
# Воспроизводит видимые снаружи отличия NeCompositor 0.1.0 (форк labwc 0.8.4):
#   каталог конфигов/тем, переменные NECO_*, XDG_CURRENT_DESKTOP, имя в --help/--version.
# Сообщения об устаревших опциях намеренно оставлены как есть ("labwc").
# <labwc_config> в rc.xml по-прежнему принимается (его использует NeDE), <neco_config> - тоже.
sub() {   # sub FILE SED_EXPR GREP_PATTERN_THAT_MUST_EXIST_AFTER
    local f="$1" expr="$2" check="$3"
    [ -f "$f" ] || die "Нет файла $f - исходники labwc изменились, поправьте скрипт"
    sed -i -E "$expr" "$f"
    grep -q -F -e "$check" "$f" || die "Переименование не применилось в $f (ожидалось: $check)"
}

rebrand() {
    local d="$1"
    info "Переименование labwc -> necompositor"

    # переменные окружения (только строковые литералы)
    grep -rlE '"LABWC_[A-Z_]+"' "$d/src" "$d/include" 2>/dev/null \
        | xargs -r sed -i -E 's/"LABWC_([A-Z_]+)"/"NECO_\1"/g'
    grep -rqE '"NECO_PID"' "$d/src" || die "Переименование NECO_PID не применилось"

    # каталоги конфигов и тем: ~/.config/necompositor, .../themes/<name>/necompositor
    sub "$d/src/common/dir.c" 's/\.path = "labwc"/.path = "necompositor"/' '.path = "necompositor"'
    sub "$d/src/common/dir.c" 's#%s/%s/%s/labwc/%s#%s/%s/%s/necompositor/%s#' '/necompositor/%s'

    # корневой элемент конфига: добавляем <neco_config>, <labwc_config> и <openbox_config> остаются
    grep -q 'string_truncate_at_pattern(nodename, ".labwc_config");' "$d/src/config/rcxml.c" \
        || die "rcxml.c: не найден разбор .labwc_config"
    # после первого вхождения: awk вместо GNU sed ("0,/re/" и "\n" в замене есть не во всех sed)
    local rc_tmp
    rc_tmp="$(mktemp)"
    awk '{ print }
         !done && index($0, "string_truncate_at_pattern(nodename, \".labwc_config\");") {
             sub(/string_truncate_at_pattern.*/, "")
             print $0 "string_truncate_at_pattern(nodename, \".neco_config\");"
             done = 1
         }' "$d/src/config/rcxml.c" > "$rc_tmp" && cat "$rc_tmp" > "$d/src/config/rcxml.c"
    rm -f "$rc_tmp"
    grep -q '".neco_config"' "$d/src/config/rcxml.c" || die "rcxml.c: .neco_config не добавлен"

    sub "$d/src/config/rcxml.c" 's/xstrdup\("labwc"\)/xstrdup("necompositor")/' 'xstrdup("necompositor")'
    sub "$d/src/config/session.c" 's/"labwc:wlroots"/"necompositor:wlroots"/' '"necompositor:wlroots"'
    sub "$d/src/main.c" 's/Usage: labwc /Usage: necompositor /' 'Usage: necompositor '
    sub "$d/src/main.c" 's/printf\("labwc %s/printf("necompositor %s/' 'printf("necompositor %s'
    sub "$d/src/main.c" 's/"labwc - %o"/"necompositor - %o"/' '"necompositor - %o"'
    # не критично, поэтому без проверки
    sed -i -E 's/pixman labwc/pixman necompositor/' "$d/src/server.c" 2>/dev/null || true
    sed -i -E 's/set_app_id\(wlr_output, "labwc"\)/set_app_id(wlr_output, "necompositor")/' "$d/src/output.c" 2>/dev/null || true
}

apply_patches() {
    local d="$1" dir p n=0
    # compositor/patches - собственные правки NeCompositor (идут вместе с NeDE),
    # затем --patches=DIR, если задан. Применяются по порядку имён файлов.
    for dir in "$OUT_DIR/patches" "$PATCHES_DIR"; do
        [ -n "$dir" ] || continue
        [ -d "$dir" ] || { [ "$dir" = "$OUT_DIR/patches" ] && continue; die "Нет каталога патчей: $dir"; }
        for p in "$dir"/*.patch; do
            [ -e "$p" ] || continue
            info "Патч: $(basename "$p")"
            git -C "$d" apply "$p" || die "Патч не применился: $p (при обновлении labwc его нужно поправить)"
            n=$((n + 1))
        done
    done
    ok "Применено патчей: $n"
}

# ---------- сборка ----------
main() {
    [ "$INSTALL_DEPS" = 1 ] && install_build_deps
    pick_workdir
    # Подпроекты wlroots (libdrm, libxkbcommon...) собираются с -Werror, а gcc 14 находит новые
    # предупреждения в их коде. Предупреждения оставляем, но ошибками их не считаем.
    export CFLAGS="${CFLAGS:+$CFLAGS }-Wno-error"
    check_tools
    check_pkgs

    mkdir -p "$WORKDIR"
    local stage="$WORKDIR/stage" src="$WORKDIR/labwc" wlsrc="$WORKDIR/wlroots"
    mkdir -p "$stage"

    # --- wlroots ---
    export PKG_CONFIG_PATH="$stage/lib/pkgconfig:$stage/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export LD_LIBRARY_PATH="$stage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    local sysv=""
    sysv="$(pkg-config --modversion wlroots-0.20 2>/dev/null || true)"
    if [ "$USE_SYSTEM_WLROOTS" = 1 ] && [ -n "$sysv" ] && ver_ge "$sysv" "0.20.1"; then
        ok "Использую системный wlroots $sysv"
    else
        info "Загрузка wlroots $WLROOTS_VERSION"
        rm -rf "$wlsrc"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$WLROOTS_VERSION" \
            https://gitlab.freedesktop.org/wlroots/wlroots.git "$wlsrc" \
            || die "Не удалось скачать wlroots $WLROOTS_VERSION с gitlab.freedesktop.org"

        # wayland и wayland-protocols: версии, которые просит сам wlroots
        local wl_need wp_need
        wl_need="$(req_ver "$wlsrc" wayland-server)"; [ -n "$wl_need" ] || wl_need="1.24.0"
        wp_need="$(req_ver "$wlsrc" wayland-protocols)"; [ -n "$wp_need" ] || wp_need="1.39"
        if ! pkg-config --atleast-version="$wl_need" wayland-server 2>/dev/null; then
            pkg-config --exists libffi expat 2>/dev/null \
                || die "Для сборки wayland нужны libffi-dev и libexpat1-dev"
            local wl_tag="$wl_need"
            [ "$(printf '%s' "$wl_tag" | tr -cd . | wc -c)" -ge 2 ] || wl_tag="$wl_tag.0"
            build_dep wayland https://gitlab.freedesktop.org/wayland/wayland.git "$wl_tag" "$stage" \
                -Ddocumentation=false -Dtests=false -Ddtd_validation=false
            BUILT_WAYLAND=1
        fi
        if ! pkg-config --atleast-version="$wp_need" wayland-protocols 2>/dev/null; then
            build_dep wayland-protocols https://gitlab.freedesktop.org/wayland/wayland-protocols.git \
                "$wp_need" "$stage" -Dtests=false
        fi
        local px_need
        px_need="$(req_ver "$wlsrc" pixman-1)"
        if [ -n "$px_need" ] && ! pkg-config --atleast-version="$px_need" pixman-1 2>/dev/null; then
            local px_tag="$px_need"
            [ "$(printf '%s' "$px_tag" | tr -cd . | wc -c)" -ge 2 ] || px_tag="$px_tag.0"
            build_dep pixman https://gitlab.freedesktop.org/pixman/pixman.git "pixman-$px_tag" "$stage" \
                -Dtests=disabled -Ddemos=disabled
            BUILT_PIXMAN=1
        fi
        check_meson_deps "$wlsrc"

        info "Конфигурация wlroots"
        quiet meson setup "$wlsrc/build" "$wlsrc" --prefix="$stage" --libdir=lib \
            --buildtype=release --wrap-mode=default -Dexamples=false
        info "Компиляция wlroots (несколько минут)"
        quiet meson compile -C "$wlsrc/build" -j "$JOBS"
        quiet meson install -C "$wlsrc/build"
        ok "wlroots собран"
    fi
    pkg-config --atleast-version=0.20.1 wlroots-0.20 || die "wlroots-0.20 >= 0.20.1 не найден после сборки"

    # --- labwc / necompositor ---
    if [ -n "$LABWC_SRC" ]; then
        src="$LABWC_SRC"
        info "Использую исходники: $src (без автоматического переименования)"
    else
        info "Загрузка labwc $LABWC_VERSION"
        rm -rf "$src"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$LABWC_VERSION" https://github.com/labwc/labwc.git "$src" \
            || die "Не удалось скачать labwc $LABWC_VERSION"
        rebrand "$src"
        apply_patches "$src"
        # версия берётся из `git describe --dirty`, поэтому коммитим и ставим метку
        git -C "$src" -c user.name=NeDE -c user.email=nede@localhost commit -qam "NeCompositor $NECO_VERSION"
        git -C "$src" -c user.name=NeDE -c user.email=nede@localhost tag -a -f -m "NeCompositor $NECO_VERSION" "v${NECO_VERSION}-labwc-${LABWC_VERSION}" >/dev/null
    fi

    info "Сборка necompositor"
    rm -rf "$src/build"
    # libsfdo собирается статически как subproject labwc - отдельные libsfdo-* в системе не нужны
    quiet meson setup "$src/build" "$src" --prefix=/usr/local --buildtype=release \
        -Dman-pages=disabled -Dlabnag=disabled -Dsystemd-session=disabled \
        --wrap-mode=default --force-fallback-for=libsfdo
    quiet meson compile -C "$src/build" -j "$JOBS"
    local inst="$WORKDIR/inst"
    rm -rf "$inst"
    quiet meson install -C "$src/build" --destdir "$inst" --skip-subprojects
    local bin
    bin="$(find "$inst" -type f \( -name labwc -o -name necompositor \) -perm -u+x | head -n1)"
    [ -n "$bin" ] || die "Не нашёл собранный бинарник в $inst"

    # --- упаковка в compositor/ ---
    info "Упаковка в $OUT_DIR"
    mkdir -p "$OUT_DIR/bin" "$OUT_DIR/lib"
    install -m755 "$bin" "$OUT_DIR/bin/necompositor"
    strip --strip-unneeded "$OUT_DIR/bin/necompositor" 2>/dev/null || true

    rm -f "$OUT_DIR"/lib/libwlroots-*.so*          # старые wlroots (0.18) больше не нужны
    local wlroots_libdir
    wlroots_libdir="$(pkg-config --variable=libdir wlroots-0.20)"
    cp -a "$wlroots_libdir"/libwlroots-0.20.so* "$OUT_DIR/lib/"
    strip --strip-unneeded "$OUT_DIR"/lib/libwlroots-0.20.so.* 2>/dev/null || true

    if [ "$BUNDLE_SYSTEM_LIBS" = 1 ] || [ "$BUILT_WAYLAND" = 1 ]; then
        # как и раньше: кладём в бандл libwayland и libdrm, с которыми собран wlroots
        local so path real name
        local libs_to_bundle="libwayland-server.so.0 libwayland-client.so.0 libdrm.so.2"
        [ "$BUILT_PIXMAN" = 1 ] && libs_to_bundle="$libs_to_bundle libpixman-1.so.0"
        for so in $libs_to_bundle; do
            path="$(LD_LIBRARY_PATH="$stage/lib" ldd "$OUT_DIR/lib/libwlroots-0.20.so" 2>/dev/null \
                    | awk -v s="$so" '$1 == s {print $3}')"
            [ -z "$path" ] && path="$(LD_LIBRARY_PATH="$stage/lib" ldd "$OUT_DIR/bin/necompositor" \
                    | awk -v s="$so" '$1 == s {print $3}')"
            [ -n "$path" ] || { warn "Не нашёл $so для бандла, пропускаю"; continue; }
            real="$(readlink -f "$path")"; name="$(basename "$real")"
            install -m755 "$real" "$OUT_DIR/lib/$name"
            ln -sfn "$name" "$OUT_DIR/lib/$so"
            ln -sfn "$so" "$OUT_DIR/lib/${so%%.so*}.so"
        done
    fi

    # Всё, что necompositor/wlroots линкуют из локальной сборки (libdrm, libxkbcommon, pixman,
    # wayland... если они собирались как подпроекты), должно лежать в бандле: иначе при запуске
    # подхватятся более старые системные версии с теми же soname.
    local sn lpath lreal lname bundled=0 libs_list
    libs_list="$(mktemp)"
    { ldd "$OUT_DIR/bin/necompositor"; ldd "$OUT_DIR"/lib/libwlroots-0.20.so; } 2>/dev/null \
        | awk -v p="$stage/lib/" 'index($3, p) == 1 {print $1, $3}' | sort -u > "$libs_list" || true
    while read -r sn lpath; do
        lreal="$(readlink -f "$lpath")"; lname="$(basename "$lreal")"
        install -m755 "$lreal" "$OUT_DIR/lib/$lname"
        [ "$sn" = "$lname" ] || ln -sfn "$lname" "$OUT_DIR/lib/$sn"
        bundled=$((bundled + 1))
    done < "$libs_list"
    rm -f "$libs_list"
    [ "$bundled" -eq 0 ] || info "Из локальной сборки в бандл добавлено библиотек: $bundled"

    echo "$NECO_VERSION" > "$OUT_DIR/VERSION"

    # --- проверка ---
    info "Проверка"
    local missing
    missing="$(LD_LIBRARY_PATH="$OUT_DIR/lib" ldd "$OUT_DIR/bin/necompositor" | awk '/not found/ {print $1}' | sort -u | tr '\n' ' ')"
    [ -z "$missing" ] || warn "Не хватает библиотек (их доставит install.sh): $missing"
    LD_LIBRARY_PATH="$OUT_DIR/lib" "$OUT_DIR/bin/necompositor" --version || warn "--version не запустился"

    [ "$KEEP" = 1 ] || { rm -rf "$WORKDIR"; }
    ok "Готово: NeCompositor $NECO_VERSION (labwc $LABWC_VERSION, wlroots $WLROOTS_VERSION) в $OUT_DIR"
    echo "Дальше: ./install.sh"
}

main
