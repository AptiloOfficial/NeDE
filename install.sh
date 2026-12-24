#!/bin/sh
#
# NeDE — Efficient Desktop Environment
# Universal Installer v0.3.1 (binary compositor + source components)
#
# The installer is written for bash. The shebang is plain sh only so that this start-up check works
# on systems that have nothing but BusyBox sh (Alpine): it re-runs itself with bash, or tells you
# what to install. Nothing below this block is parsed by the plain sh.
if [ -z "${BASH_VERSION:-}" ]; then
    if command -v bash >/dev/null 2>&1; then
        exec bash "$0" "$@"
    fi
    echo "NeDE installer needs bash. On Alpine run as root:  apk add bash   and then ./install.sh again" >&2
    exit 1
fi

set -e

# ============ ЦВЕТА ============
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
NC='\033[0m'

# ============ ПУТИ ============
NEDE_VERSION="0.3.1"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUNDLE_DIR="${SCRIPT_DIR}/compositor"
# Версия NeCompositor - из бандла (compositor/VERSION). 0.1.x = labwc 0.8.x + wlroots 0.18,
# 0.2.x = labwc 0.20.x + wlroots 0.20 (нужен libinput >= 1.26).
NECOMPOSITOR_VERSION="$(tr -d '[:space:]' 2>/dev/null < "$BUNDLE_DIR/VERSION" || true)"
[ -n "$NECOMPOSITOR_VERSION" ] || NECOMPOSITOR_VERSION="0.1.0"

NECO_INSTALL_DIR="/usr/local/lib/necompositor"
NECO_BIN="/usr/local/bin/necompositor"
NECO_BUNDLE_LIB="/usr/local/lib/necompositor/lib"
NECO_OK=0   # 1 = NeCompositor installed and all its libraries resolved
FORCE_BUILD=0      # --build-compositor: always build NeCompositor locally
NO_ANIMATIONS=0    # --no-animations: write NECO_ANIMATIONS=off

# ============ ЯЗЫК ============
LANG_CODE="${NEDE_LANG:-}"

detect_lang() {
    [ -n "$LANG_CODE" ] && return
    case "${LANG:-en_US.UTF-8}" in
        ru_*|be_*|uk_*|kk_*) LANG_CODE="ru" ;;
        zh_*|ja_*|ko_*)      LANG_CODE="zh" ;;
        *)                    LANG_CODE="en" ;;
    esac
}

declare -A MSG_EN MSG_RU MSG_ZH

MSG_EN[title]="NeDE Installer v${NEDE_VERSION}"
MSG_EN[choose_lang]="Choose language"
MSG_EN[detected_distro]="Detected distribution"
MSG_EN[installing_deps]="Installing runtime dependencies"
MSG_EN[deps_installed]="Dependencies installed"
MSG_EN[unknown_distro]="Unknown distribution"
MSG_EN[install_manually]="Please install dependencies manually"
MSG_EN[installing_compositor]="Installing NeCompositor from bundle"
MSG_EN[session_running]="A NeDE session is running. Files are replaced safely, but log out and back in after the installation to start the new version."
MSG_EN[compositor_installed]="NeCompositor installed"
MSG_EN[compositor_missing]="Bundled NeCompositor not found, using labwc fallback"
MSG_EN[building]="Building NeDE components"
MSG_EN[build_done]="Build completed"
MSG_EN[installing]="Installing NeDE"
MSG_EN[installed]="NeDE installed"
MSG_EN[configuring]="Configuring session"
MSG_EN[uninstalled]="NeDE uninstalled"
MSG_EN[success]="NeDE ${NEDE_VERSION} installed successfully!"
MSG_EN[what_next]="What next"
MSG_EN[step1]="1. Log out from current session"
MSG_EN[step2]="2. Select 'NeDE' in your display manager"
MSG_EN[step3]="3. Log in"
MSG_EN[thanks]="Thank you for installing NeDE!"
MSG_EN[checking_libs]="Checking NeCompositor shared libraries"
MSG_EN[libs_ok]="All NeCompositor libraries found"
MSG_EN[libs_missing]="Missing libraries"
MSG_EN[libs_installing]="Installing missing packages"
MSG_EN[libs_unresolved]="Could not resolve automatically"
MSG_EN[libs_hint]="Try: sudo apt install apt-file && sudo apt-file update, then run the installer again"
MSG_EN[libs_fallback]="NeCompositor cannot start, session will use labwc"
MSG_EN[libinput_old]="libinput %s is older than 1.26 required by NeCompositor %s - it may fail to start; update libinput (newer distro release or backports)"
MSG_EN[bundle_old]="compositor/ contains the OLD prebuilt NeCompositor %s (labwc 0.8.x): no new desktop menu, no animations. Run ./scripts/build-necompositor.sh first (it must end with \"Done\"), then ./install.sh again"
MSG_EN[probe_fail]="The bundled NeCompositor cannot start on this system: %s"
MSG_EN[probe_build_ask]="Build NeCompositor for this system now? It installs the packages needed for the build (needs root or sudo) and takes a few minutes. [Y/n] "
MSG_EN[bundle_old_ask]="Build the new NeCompositor now? The bundle in compositor/ is the old prebuilt %s (no NeDE menu, no animations). It installs the packages needed for the build (needs root or sudo) and takes a few minutes. [Y/n] "
MSG_EN[no_privileges]="Not running as root and neither sudo nor doas is installed. Log in as root (su -) and run the installer again, or install sudo first."
MSG_EN[probe_building]="Building NeCompositor (scripts/build-necompositor.sh)"
MSG_EN[probe_build_failed]="Local build of NeCompositor failed"
MSG_EN[probe_skip]="Using the distribution's labwc instead (no NeDE menu, no animations). To build NeCompositor later: ./scripts/build-necompositor.sh, then ./install.sh"
MSG_EN[anim_weak]="Modest hardware (CPU threads: %s, RAM: %s MB) - animations are better turned off"
MSG_EN[anim_ask_y]="Enable window and menu animations? [Y/n] "
MSG_EN[anim_ask_n]="Enable window and menu animations? Not recommended on this hardware. [y/N] "
MSG_EN[anim_off_set]="Animations turned off (NECO_ANIMATIONS=off in %s). Turn on again: NeDE Settings -> Appearance -> Windows"

MSG_RU[title]="Установщик NeDE v${NEDE_VERSION}"
MSG_RU[choose_lang]="Выберите язык"
MSG_RU[detected_distro]="Обнаружен дистрибутив"
MSG_RU[installing_deps]="Установка runtime-зависимостей"
MSG_RU[deps_installed]="Зависимости установлены"
MSG_RU[unknown_distro]="Неизвестный дистрибутив"
MSG_RU[install_manually]="Установите зависимости вручную"
MSG_RU[installing_compositor]="Установка NeCompositor из бандла"
MSG_RU[session_running]="Сейчас запущена сессия NeDE. Файлы заменяются безопасно, но после установки выйдите из сессии и войдите снова, чтобы запустилась новая версия."
MSG_RU[compositor_installed]="NeCompositor установлен"
MSG_RU[compositor_missing]="Бандл NeCompositor не найден, fallback на labwc"
MSG_RU[building]="Сборка компонентов NeDE"
MSG_RU[build_done]="Сборка завершена"
MSG_RU[installing]="Установка NeDE"
MSG_RU[installed]="NeDE установлена"
MSG_RU[configuring]="Настройка сессии"
MSG_RU[uninstalled]="NeDE удалена"
MSG_RU[success]="NeDE ${NEDE_VERSION} успешно установлена!"
MSG_RU[what_next]="Что дальше"
MSG_RU[step1]="1. Выйдите из текущей сессии"
MSG_RU[step2]="2. Выберите 'NeDE' в менеджере входа"
MSG_RU[step3]="3. Войдите в систему"
MSG_RU[thanks]="Спасибо за установку NeDE!"
MSG_RU[checking_libs]="Проверка библиотек NeCompositor"
MSG_RU[libs_ok]="Все библиотеки NeCompositor найдены"
MSG_RU[libs_missing]="Не хватает библиотек"
MSG_RU[libs_installing]="Установка недостающих пакетов"
MSG_RU[libs_unresolved]="Не удалось определить автоматически"
MSG_RU[libs_hint]="Попробуйте: sudo apt install apt-file && sudo apt-file update, затем запустите установщик снова"
MSG_RU[libs_fallback]="NeCompositor не запускается, сессия будет использовать labwc"
MSG_RU[libinput_old]="libinput %s старее 1.26, который нужен NeCompositor %s - композитор может не запуститься; обновите libinput (более новый релиз дистрибутива или backports)"
MSG_RU[bundle_old]="В compositor/ лежит СТАРЫЙ готовый NeCompositor %s (labwc 0.8.x): без нового меню и анимаций. Сначала запустите ./scripts/build-necompositor.sh (он должен закончиться словом «Готово»), затем снова ./install.sh"
MSG_RU[probe_fail]="Готовый NeCompositor из архива не запускается в этой системе: %s"
MSG_RU[probe_build_ask]="Собрать NeCompositor под эту систему сейчас? Будут установлены пакеты для сборки (нужен root или sudo), это займёт несколько минут. [Y/n] "
MSG_RU[bundle_old_ask]="Собрать новый NeCompositor сейчас? В compositor/ лежит старый готовый %s (без меню NeDE и анимаций). Будут установлены пакеты для сборки (нужен root или sudo), это займёт несколько минут. [Y/n] "
MSG_RU[no_privileges]="Установщик запущен не от root, и нет ни sudo, ни doas. Зайдите под root (su -) и запустите установщик снова или сначала установите sudo."
MSG_RU[probe_building]="Сборка NeCompositor (scripts/build-necompositor.sh)"
MSG_RU[probe_build_failed]="Локальная сборка NeCompositor не удалась"
MSG_RU[probe_skip]="Вместо него используется labwc из дистрибутива (без меню NeDE и анимаций). Собрать NeCompositor позже: ./scripts/build-necompositor.sh, затем ./install.sh"
MSG_RU[anim_weak]="Скромное железо (потоков CPU: %s, ОЗУ: %s МБ) - анимации лучше отключить"
MSG_RU[anim_ask_y]="Включить анимации окон и меню? [Y/n] "
MSG_RU[anim_ask_n]="Включить анимации окон и меню? На этом железе не рекомендуется. [y/N] "
MSG_RU[anim_off_set]="Анимации отключены (NECO_ANIMATIONS=off в %s). Включить снова: Настройки NeDE -> Оформление -> Окна"

MSG_ZH[title]="NeDE 安装程序 v${NEDE_VERSION}"
MSG_ZH[choose_lang]="选择语言"
MSG_ZH[detected_distro]="检测到的发行版"
MSG_ZH[installing_deps]="安装运行时依赖"
MSG_ZH[deps_installed]="依赖已安装"
MSG_ZH[unknown_distro]="未知发行版"
MSG_ZH[install_manually]="请手动安装依赖"
MSG_ZH[installing_compositor]="从包安装 NeCompositor"
MSG_ZH[session_running]="检测到正在运行的 NeDE 会话。文件会被安全替换，安装完成后请注销并重新登录以使用新版本。"
MSG_ZH[compositor_installed]="NeCompositor 已安装"
MSG_ZH[compositor_missing]="未找到 NeCompositor 包，回退到 labwc"
MSG_ZH[building]="编译 NeDE 组件"
MSG_ZH[build_done]="编译完成"
MSG_ZH[installing]="安装 NeDE"
MSG_ZH[installed]="NeDE 已安装"
MSG_ZH[configuring]="配置会话"
MSG_ZH[uninstalled]="NeDE 已卸载"
MSG_ZH[success]="NeDE ${NEDE_VERSION} 安装成功！"
MSG_ZH[what_next]="下一步"
MSG_ZH[step1]="1. 注销当前会话"
MSG_ZH[step2]="2. 在登录管理器选择 'NeDE'"
MSG_ZH[step3]="3. 登录"
MSG_ZH[thanks]="感谢安装 NeDE！"
MSG_ZH[checking_libs]="检查 NeCompositor 共享库"
MSG_ZH[libs_ok]="已找到 NeCompositor 的所有库"
MSG_ZH[libs_missing]="缺少库"
MSG_ZH[libs_installing]="安装缺失的软件包"
MSG_ZH[libs_unresolved]="无法自动解决"
MSG_ZH[libs_hint]="请尝试: sudo apt install apt-file && sudo apt-file update, 然后重新运行安装程序"
MSG_ZH[libs_fallback]="NeCompositor 无法启动，会话将使用 labwc"
MSG_ZH[libinput_old]="libinput %s 低于 NeCompositor %s 所需的 1.26，合成器可能无法启动；请更新 libinput（更新的发行版或 backports）"
MSG_ZH[bundle_old]="compositor/ 中是旧的预编译 NeCompositor %s（labwc 0.8.x）：没有新的桌面菜单和动画。请先运行 ./scripts/build-necompositor.sh（应以“完成”结束），然后再运行 ./install.sh"
MSG_ZH[probe_fail]="自带的 NeCompositor 无法在此系统上启动：%s"
MSG_ZH[probe_build_ask]="现在为此系统编译 NeCompositor 吗？将安装编译所需的软件包（需要 root 或 sudo），耗时几分钟。[Y/n] "
MSG_ZH[bundle_old_ask]="现在编译新的 NeCompositor 吗？compositor/ 中是旧的预编译版本 %s（没有 NeDE 菜单和动画）。将安装编译所需的软件包（需要 root 或 sudo），耗时几分钟。[Y/n] "
MSG_ZH[no_privileges]="当前不是 root 用户，也没有安装 sudo 或 doas。请以 root 身份登录（su -）后重新运行安装程序，或先安装 sudo。"
MSG_ZH[probe_building]="正在编译 NeCompositor (scripts/build-necompositor.sh)"
MSG_ZH[probe_build_failed]="本地编译 NeCompositor 失败"
MSG_ZH[probe_skip]="改用发行版的 labwc（没有 NeDE 菜单和动画）。以后编译 NeCompositor：./scripts/build-necompositor.sh，然后 ./install.sh"
MSG_ZH[anim_weak]="硬件配置较低（CPU 线程：%s，内存：%s MB）- 建议关闭动画"
MSG_ZH[anim_ask_y]="启用窗口和菜单动画？[Y/n] "
MSG_ZH[anim_ask_n]="启用窗口和菜单动画？不建议在此硬件上启用。[y/N] "
MSG_ZH[anim_off_set]="动画已关闭（%s 中的 NECO_ANIMATIONS=off）。重新开启：NeDE 设置 -> 外观 -> 窗口"

t() {
    case "$LANG_CODE" in
        ru) echo "${MSG_RU[$1]}" ;;
        zh) echo "${MSG_ZH[$1]}" ;;
        *)  echo "${MSG_EN[$1]}" ;;
    esac
}

# ============ ЛОГОТИП ============
print_logo() {
    echo -e "${CYAN}"
    cat << "EOF"
    _   _      ____  _____
   | \ | |    |  _ \| ____|
   |  \| | ___| | | |  _|
   | |\  |/ _ \ |_| | |___
   |_| \_|\___/____/|_____|
EOF
    echo -e "   NeDE — Efficient Desktop Environment v${NEDE_VERSION}"
    echo -e "${NC}"
}

log_info() { echo -e "${BLUE}[INFO]${NC} $1"; }
log_ok()   { echo -e "${GREEN}[ OK ]${NC} $1"; }
log_warn() { echo -e "${YELLOW}[WARN]${NC} $1"; }

# `sudo` as a function: as root the commands run directly (minimal containers and a fresh Alpine have
# no sudo at all), otherwise sudo, or doas when that is what the system has. All the "sudo ..." lines
# below go through it unchanged.
sudo() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif type -P sudo >/dev/null 2>&1; then          # type -P: only real files; `command -v` would find this function
        command sudo "$@"
    elif type -P doas >/dev/null 2>&1; then
        doas "$@"
    else
        log_warn "$(t no_privileges)"
        return 127
    fi
}

# Fail early, before anything is half-installed
check_privileges() {
    [ "$(id -u)" -eq 0 ] && return 0
    type -P sudo >/dev/null 2>&1 && return 0
    type -P doas >/dev/null 2>&1 && return 0
    echo -e "${RED}[FAIL]${NC} $(t no_privileges)" >&2
    exit 1
}

# musl systems (Alpine) have no ldconfig; on glibc it lives in /sbin, which a normal user's PATH may lack
run_ldconfig() {
    local l
    for l in /sbin/ldconfig /usr/sbin/ldconfig; do
        if [ -x "$l" ]; then sudo "$l" || true; return 0; fi
    done
    if command -v ldconfig >/dev/null 2>&1; then sudo ldconfig || true; fi
    return 0
}
log_err()  { echo -e "${RED}[FAIL]${NC} $1"; }

# ============ ЯЗЫК ============
choose_language() {
    [ -n "$LANG_CODE" ] && return
    [ ! -t 0 ] && { detect_lang; return; }

    echo ""
    echo -e "${CYAN}Choose language / Выберите язык / 选择语言${NC}"
    echo "  1) English"
    echo "  2) Русский"
    echo "  3) 中文 (Chinese)"
    echo ""
    read -p "Enter choice [1-3] (default: auto): " choice
    case "$choice" in
        1) LANG_CODE="en" ;;
        2) LANG_CODE="ru" ;;
        3) LANG_CODE="zh" ;;
        *) detect_lang ;;
    esac
}

# ============ ДИСТРИБУТИВ ============
detect_distro() {
    if [ -f /etc/os-release ]; then
        . /etc/os-release
        DISTRO="$ID"
        DISTRO_NAME="$PRETTY_NAME"
    else
        DISTRO="unknown"
        DISTRO_NAME="Unknown Linux"
    fi
    log_info "$(t detected_distro): ${DISTRO_NAME}"
}

# ============ ЗАВИСИМОСТИ (runtime only) ============
install_deps() {
    case "$DISTRO" in
        debian|ubuntu|linuxmint|pop|kali|raspbian)
            log_info "$(t installing_deps) (apt)..."
            sudo apt update
            sudo apt install -y --no-install-recommends \
                build-essential pkg-config gettext brightnessctl \
                libgtk-3-dev libgtk-layer-shell-dev libvte-2.91-dev \
                libpolkit-gobject-1-dev libpolkit-agent-1-dev libpam0g-dev \
                lua5.3 lua-lgi lua-filesystem \
                lightdm lightdm-gtk-greeter \
                pipewire pipewire-pulse wireplumber rtkit \
                network-manager bluez \
                pulseaudio-utils libnotify-bin librsvg2-common \
                grim slurp wl-clipboard wlrctl \
                swaybg \
                fonts-dejavu-core \
                xwayland \
                curl ca-certificates
            ;;
        arch|manjaro|endeavouros|garuda|artix)
            log_info "$(t installing_deps) (pacman)..."
            sudo pacman -S --needed --noconfirm \
                base-devel pkgconf gettext brightnessctl \
                gtk3 gtk-layer-shell vte3 \
                polkit lua lua-lgi lua-filesystem \
                lightdm lightdm-gtk-greeter \
                pipewire pipewire-pulse wireplumber rtkit \
                networkmanager bluez bluez-utils \
                grim slurp wl-clipboard wlrctl \
                swaybg \
                ttf-dejavu \
                xorg-xwayland \
                curl
            ;;
        fedora|rhel|centos|rocky|almalinux)
            log_info "$(t installing_deps) (dnf)..."
            sudo dnf install -y \
                gcc make pkgconfig gettext brightnessctl \
                gtk3-devel gtk-layer-shell-devel vte291-devel \
                polkit-devel pam-devel \
                lua lua-lgi lua-filesystem \
                lightdm lightdm-gtk-greeter \
                pipewire pipewire-pulseaudio wireplumber rtkit \
                NetworkManager bluez \
                grim slurp wl-clipboard wlrctl \
                swaybg \
                dejavu-sans-fonts \
                xorg-x11-server-Xwayland \
                curl
            ;;
        opensuse*|suse|sles)
            log_info "$(t installing_deps) (zypper)..."
            sudo zypper install -y \
                gcc make pkg-config gettext-tools brightnessctl \
                gtk3-devel gtk-layer-shell-devel vte-devel \
                polkit-devel pam-devel \
                lua53 lua53-lgi lua53-filesystem \
                lightdm lightdm-gtk-greeter \
                pipewire pipewire-pulseaudio wireplumber rtkit \
                NetworkManager bluez \
                grim slurp wl-clipboard wlrctl \
                swaybg \
                dejavu-fonts \
                xwayland \
                curl
            ;;
        alpine)
            log_info "$(t installing_deps) (apk)..."
            sudo apk add \
                build-base pkgconf \
                gtk+3.0-dev gtk-layer-shell-dev vte3-dev \
                polkit-dev linux-pam-dev \
                lua5.3 lua-lgi lua-filesystem \
                lightdm lightdm-gtk-greeter \
                pipewire pipewire-pulse wireplumber rtkit \
                networkmanager bluez \
                grim slurp wl-clipboard wlrctl \
                swaybg \
                font-dejavu \
                xwayland \
                curl
            ;;
        *)
            log_warn "$(t unknown_distro): $DISTRO"
            log_warn "$(t install_manually)"
            ;;
    esac
    log_ok "$(t deps_installed)"
}

# ============ УСТАНОВКА NECOMPOSITOR ИЗ БАНДЛА ============
# ============ БЕЗОПАСНАЯ ЗАМЕНА ФАЙЛОВ ============
# Установщик можно запускать и внутри работающей сессии. Композитор, панель и другие
# процессы держат свои библиотеки и кеши в памяти (mmap). Если перезаписать такой файл
# "на месте" (cp поверх, tee, >), страницы меняются прямо под работающим процессом: он
# падает (SIGILL/SIGBUS), а когда это композитор — сессия закрывается и вы оказываетесь
# в экране входа. Поэтому новый файл кладётся рядом и подменяется переименованием:
# у него новый inode, старые процессы доживают со старым файлом, новые берут новый.

# install_libs_atomic SRC_DIR DST_DIR — копирует *.so* (симлинки остаются симлинками)
install_libs_atomic() {
    local src_dir="$1" dst_dir="$2" f name tmp rc=0
    for f in "$src_dir"/*.so*; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        name="$(basename "$f")"
        tmp="$dst_dir/.$name.new.$$"
        if [ -L "$f" ]; then
            sudo ln -sfn "$(readlink "$f")" "$tmp" || { rc=1; continue; }
        else
            sudo install -m755 "$f" "$tmp" || { rc=1; continue; }
        fi
        sudo mv -f "$tmp" "$dst_dir/$name" || { sudo rm -f "$tmp"; rc=1; }
    done
    return $rc
}

# copy_replace SRC... DST — как cp -r, но существующие файлы удаляются перед записью
# (иначе перезаписанный "на месте" кеш иконок, который GTK держит в памяти, роняет панель)
copy_replace() {
    sudo cp -r --remove-destination "$@" 2>/dev/null || sudo cp -r "$@" 2>/dev/null || true
}

warn_if_session_running() {
    if pgrep -x necompositor >/dev/null 2>&1 || pgrep -x labwc >/dev/null 2>&1; then
        log_warn "$(t session_running)"
    fi
}

install_necompositor_bundle() {
    if [ ! -d "$BUNDLE_DIR" ]; then
        log_warn "$(t compositor_missing)"
        return 1
    fi

    log_info "$(t installing_compositor)..."

    # 1) Создаём каталог установки
    sudo mkdir -p "$NECO_INSTALL_DIR"
    sudo mkdir -p "$NECO_BUNDLE_LIB"

    # 2) Бинарник и wrapper
    sudo install -Dm755 "$BUNDLE_DIR/bin/necompositor" \
         "$NECO_INSTALL_DIR/necompositor"

    # Wrapper — генерируем сами (правильная версия с readlink)
    local wrapper_tmp="$NECO_INSTALL_DIR/.necompositor-wrapper.new.$$"
    sudo tee "$wrapper_tmp" > /dev/null << 'EOFWRAPPER'
#!/bin/sh
# NeCompositor wrapper: sets LD_LIBRARY_PATH to use bundled libraries.
# Resolve symlink so we know the real install directory.
SELF="$(readlink -f "$0")"
SELF_DIR="$(dirname "$SELF")"

# Bundled libraries live in <install dir>/lib
if [ -d "$SELF_DIR/lib" ]; then
    export LD_LIBRARY_PATH="$SELF_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

exec "$SELF_DIR/necompositor" "$@"
EOFWRAPPER

    sudo chmod 755 "$wrapper_tmp"
    sudo mv -f "$wrapper_tmp" "$NECO_INSTALL_DIR/necompositor-wrapper"

    # 3) Библиотеки
    if [ -d "$BUNDLE_DIR/lib" ] && [ -n "$(ls -A "$BUNDLE_DIR/lib" 2>/dev/null)" ]; then
        install_libs_atomic "$BUNDLE_DIR/lib" "$NECO_BUNDLE_LIB" || \
            log_warn "Some NeCompositor libraries could not be installed"
    fi

    # Старый wlroots (например 0.18 после обновления до NeCompositor 0.2.x) больше не нужен.
    # rm только снимает имя файла: запущенный композитор доживает со своей копией в памяти.
    local old_wl
    for old_wl in "$NECO_BUNDLE_LIB"/libwlroots-*.so*; do
        [ -e "$old_wl" ] || [ -L "$old_wl" ] || continue
        case "$(basename "$old_wl")" in libwlroots-"$(bundled_wlroots_ver)".so*) continue ;; esac
        sudo rm -f "$old_wl"
    done

    # 4) Симлинк для запуска по имени
    sudo ln -sf "$NECO_INSTALL_DIR/necompositor-wrapper" "$NECO_BIN"

    # 5) Desktop entry, icons, doc, portals
    if [ -d "$BUNDLE_DIR/share" ]; then
        sudo mkdir -p /usr/local/share/wayland-sessions /usr/local/share/icons \
                      /usr/local/share/xdg-desktop-portal
        copy_replace "$BUNDLE_DIR/share/wayland-sessions/"* /usr/local/share/wayland-sessions/
        copy_replace "$BUNDLE_DIR/share/icons/"* /usr/local/share/icons/
        sudo mkdir -p /usr/local/share/doc/necompositor
        copy_replace "$BUNDLE_DIR/share/doc/necompositor/"* /usr/local/share/doc/necompositor/
        copy_replace "$BUNDLE_DIR/share/xdg-desktop-portal/"* /usr/local/share/xdg-desktop-portal/
    fi

    # 6) Обновляем кеш
    run_ldconfig

    log_ok "$(t compositor_installed)"
    return 0
}

# ============ БИБЛИОТЕКИ NECOMPOSITOR ============
# Запасная таблица soname -> пакет Debian/Ubuntu (на случай, если нет apt-file)
declare -A APT_SONAME_PKG=(
    [libwlroots-0.18.so]=libwlroots-0.18
    [libwlroots-0.20.so]=libwlroots-0.20
    [librsvg-2.so.2]=librsvg2-2
    [libsfdo-basedir.so.0]=libsfdo-basedir0
    [libsfdo-desktop.so.0]=libsfdo-desktop0
    [libsfdo-icon.so.0]=libsfdo-icon0
)

is_apt_distro() {
    case "$DISTRO" in
        debian|ubuntu|linuxmint|pop|kali|raspbian) return 0 ;;
        *) return 1 ;;
    esac
}

apt_has_pkg() { apt-cache show "$1" >/dev/null 2>&1; }

# Версия wlroots, с которой собран бандл (0.18, 0.20...), по имени libwlroots-X.Y.so
bundled_wlroots_ver() {
    local f
    f="$(ls "$BUNDLE_DIR"/lib/libwlroots-*.so 2>/dev/null | head -n1)"
    f="$(basename "${f:-libwlroots-0.18.so}")"; f="${f#libwlroots-}"; echo "${f%.so}"
}

# Базовые runtime-библиотеки, от которых зависит композитор (labwc + wlroots из бандла).
# Берём только те имена, что есть в репозитории: опечатка не ломает всю установку.
install_compositor_runtime_deps() {
    is_apt_distro || return 0
    local pkgs=() p
    # wlroots нужен тот, с которым собран композитор (из бандла); с 0.2.0 libwlroots лежит в бандле,
    # пакет ставится только если он есть в репозитории
    local wl; wl="$(bundled_wlroots_ver)"
    for p in "libwlroots-${wl}" librsvg2-2 libsfdo-basedir0 libsfdo-desktop0 libsfdo-icon0 \
             libxml2 libinput10 libseat1 libxkbcommon0 libpixman-1-0 libpango-1.0-0 libcairo2 \
             libgtk-layer-shell0 gir1.2-gtklayershell-0.1; do   # последний нужен Lua-лаунчеру (lgi)
        if apt_has_pkg "$p"; then pkgs+=("$p"); fi
    done
    if [ ${#pkgs[@]} -gt 0 ]; then
        sudo apt-get install -y --no-install-recommends "${pkgs[@]}" || \
            log_warn "Some NeCompositor runtime packages failed to install"
    fi
    return 0
}

# soname-ы, которые загрузчик не нашёл (с учётом библиотек из бандла)
missing_libs() {
    command -v ldd >/dev/null 2>&1 || return 0
    LD_LIBRARY_PATH="$NECO_BUNDLE_LIB${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
        ldd "$NECO_INSTALL_DIR/necompositor" 2>/dev/null | awk '/not found/ {print $1}' | sort -u
    return 0
}

# Бандл 0.1.x - старый готовый композитор (labwc 0.8.x): предупреждаем, что новые функции нужно собрать
bundle_is_old() {
    [ "$(printf '%s\n%s\n' "0.2.0" "$NECOMPOSITOR_VERSION" | sort -V | head -n1)" != "0.2.0" ]
}

check_bundle_current() {
    if bundle_is_old; then
        # shellcheck disable=SC2059
        log_warn "$(printf "$(t bundle_old)" "$NECOMPOSITOR_VERSION")"
    fi
    return 0
}

# NeCompositor >= 0.2.0 (labwc 0.20) требует libinput >= 1.26. Только предупреждение.
check_libinput_version() {
    local need="1.26" have=""
    # только для бандла 0.2.x и новее
    [ "$(printf '%s\n%s\n' "0.2.0" "$NECOMPOSITOR_VERSION" | sort -V | head -n1)" = "0.2.0" ] || return 0
    command -v pkg-config >/dev/null 2>&1 || return 0
    have="$(pkg-config --modversion libinput 2>/dev/null || true)"
    [ -n "$have" ] || return 0
    if [ "$(printf '%s\n%s\n' "$need" "$have" | sort -V | head -n1)" != "$need" ]; then
        # shellcheck disable=SC2059
        log_warn "$(printf "$(t libinput_old)" "$have" "$NECOMPOSITOR_VERSION")"
    fi
    return 0
}

# soname -> имя пакета: таблица, затем apt-file, затем угадывание по правилам Debian
apt_pkg_for_soname() {
    local so="$1" pkg="" cand base ver rx
    pkg="${APT_SONAME_PKG[$so]:-}"

    if [ -z "$pkg" ] && command -v apt-file >/dev/null 2>&1; then
        rx="$(printf '%s' "$so" | sed 's/\./\\./g')"
        pkg="$(apt-file --package-only --regexp search "/${rx}\$" 2>/dev/null | head -n1)"
    fi

    if [ -z "$pkg" ]; then
        base="${so%%.so*}"
        ver="${so#"$base".so}"; ver="${ver#.}"
        for cand in "${base}${ver}" "${base}-${ver}" "${base}"; do
            if [ -n "$cand" ] && apt_has_pkg "$cand"; then pkg="$cand"; break; fi
        done
    fi

    [ -n "$pkg" ] && echo "$pkg"
    return 0
}

# Проверяет бинарник по ldd и доустанавливает недостающие библиотеки (до 3 проходов).
# Возврат 0 — всё найдено, 1 — что-то осталось.
ensure_compositor_libs() {
    log_info "$(t checking_libs)..."
    local pass missing so pkg pkgs prev=""

    for pass in 1 2 3; do
        missing="$(missing_libs)"
        if [ -z "$missing" ]; then
            log_ok "$(t libs_ok)"
            return 0
        fi
        log_warn "$(t libs_missing): $(echo "$missing" | tr '\n' ' ')"

        if ! is_apt_distro; then
            log_warn "$(t libs_unresolved)"
            return 1
        fi

        pkgs=()
        for so in $missing; do
            pkg="$(apt_pkg_for_soname "$so")"
            if [ -n "$pkg" ]; then
                pkgs+=("$pkg")
            else
                log_warn "  $so: package not found"
            fi
        done
        if [ ${#pkgs[@]} -eq 0 ]; then break; fi
        if [ "${pkgs[*]}" = "$prev" ]; then break; fi   # same set as last pass: installing again won't help
        prev="${pkgs[*]}"

        log_info "$(t libs_installing): ${pkgs[*]}"
        sudo apt-get install -y --no-install-recommends "${pkgs[@]}" || break
    done

    missing="$(missing_libs)"
    if [ -z "$missing" ]; then
        log_ok "$(t libs_ok)"
        return 0
    fi
    log_err "$(t libs_unresolved): $(echo "$missing" | tr '\n' ' ')"
    log_warn "$(t libs_hint)"
    return 1
}

# ============ СБОРКА КОМПОНЕНТОВ NEDE ============
build_nede() {
    log_info "$(t building)..."
    [ ! -f Makefile ] && { log_err "Makefile not found!"; exit 1; }
    make clean >/dev/null 2>&1 || true
    make all 2>&1 | tail -20
    log_ok "$(t build_done)"
}

# ============ УСТАНОВКА NEDE ============
install_nede() {
    log_info "$(t installing)..."

    # 5 бинарников
    sudo install -Dm755 panel/nedepanel         /usr/local/bin/nedepanel
    sudo install -Dm755 desktop/nedesktop       /usr/local/bin/nedesktop
    sudo install -Dm755 nedeshot/nedess         /usr/local/bin/nedess
    sudo install -Dm755 nedeuac/nedeuac         /usr/local/bin/nedeuac
    sudo install -Dm755 launcher/nedelauncher   /usr/local/bin/nedelauncher
    sudo install -Dm755 nedeosd/nedeosd         /usr/local/bin/nedeosd
    sudo install -Dm755 nedesettings/nedesettings /usr/local/bin/nedesettings
    sudo install -Dm755 terminal/nedeterminal   /usr/local/bin/nedeterminal
    sudo install -Dm755 scripts/nede-wallpaper  /usr/local/bin/nede-wallpaper
    sudo install -Dm644 data/applications/nedesettings.desktop \
        /usr/share/applications/nedesettings.desktop
    sudo install -Dm644 data/applications/nedeterminal.desktop \
        /usr/share/applications/nedeterminal.desktop
    # переводы (gettext); без msgfmt .mo не собираются — интерфейс будет на английском
    if ls po/*.mo >/dev/null 2>&1; then
        sudo make -C po install LOCALEDIR=/usr/local/share/locale >/dev/null || \
            log_warn "Translations were not installed"
    else
        log_warn "Translations not built (install gettext)"
    fi

    # nepad (Lua-скрипт)
    if [ -f nepad/nepad.lua ]; then
        sudo install -Dm755 nepad/nepad.lua /usr/local/bin/nepad
    fi

    log_ok "$(t installed)"
}

# ============ СЕССИЯ ============
install_session_files() {
    log_info "$(t configuring)..."

    # Определяем композитор
    local compositor="labwc"
    if [ "$NECO_OK" = "1" ] && [ -x "$NECO_BIN" ]; then
        compositor="necompositor"
        log_ok "Session will use NeCompositor"
    else
        log_warn "$(t libs_fallback)"
        if ! command -v labwc >/dev/null 2>&1 && is_apt_distro; then
            sudo apt-get install -y labwc || log_warn "Could not install labwc"
        fi
    fi

    # /usr/share/wayland-sessions/nede.desktop
    sudo mkdir -p /usr/share/wayland-sessions
    sudo tee /usr/share/wayland-sessions/nede.desktop > /dev/null << EOFDESKTOP
[Desktop Entry]
Name=NeDE
Comment=NeDE Efficient Desktop Environment
Exec=env XDG_CURRENT_DESKTOP=NeDE XDG_SESSION_DESKTOP=NeDE XDG_SESSION_TYPE=wayland ${compositor}
Type=Application
EOFDESKTOP

    # Автозапуск — в каталог текущего композитора
    local autostart_dir
    if [ "$compositor" = "necompositor" ]; then
        autostart_dir="$HOME/.config/necompositor"
    else
        autostart_dir="$HOME/.config/labwc"
    fi

    mkdir -p "$autostart_dir"
    if [ ! -f "$autostart_dir/autostart" ]; then
        cat > "$autostart_dir/autostart" << 'EOFAUTO'
# NeDE autostart

# Wallpaper (NeDE Settings -> Appearance -> Wallpaper)
nede-wallpaper &

# Panel
nedepanel &

# Polkit agent
pkill -9 nedeuac 2>/dev/null
sleep 1
nohup /usr/local/bin/nedeuac >/dev/null 2>&1 &

# Desktop
nedesktop &
EOFAUTO
        chmod +x "$autostart_dir/autostart"
    fi

    # Медиа-клавиши -> nedeosd (только если rc.xml ещё нет; существующий не трогаем,
    # для него есть кнопка в NeDE Settings -> OSD)
    if [ ! -f "$autostart_dir/rc.xml" ]; then
        cat > "$autostart_dir/rc.xml" << 'EOFRC'
<?xml version="1.0"?>
<labwc_config>
  <keyboard>
    <default />
    <!-- NeDE OSD media keys -->
    <keybind key="XF86AudioRaiseVolume"><action name="Execute" command="nedeosd volume-up" /></keybind>
    <keybind key="XF86AudioLowerVolume"><action name="Execute" command="nedeosd volume-down" /></keybind>
    <keybind key="XF86AudioMute"><action name="Execute" command="nedeosd volume-mute" /></keybind>
    <keybind key="XF86AudioMicMute"><action name="Execute" command="nedeosd mic-mute" /></keybind>
    <keybind key="XF86MonBrightnessUp"><action name="Execute" command="nedeosd brightness-up" /></keybind>
    <keybind key="XF86MonBrightnessDown"><action name="Execute" command="nedeosd brightness-down" /></keybind>
    <!-- /NeDE OSD media keys -->
  </keyboard>
</labwc_config>
EOFRC
    fi

    # PAM для polkit
    if [ ! -f /etc/pam.d/polkit-1 ]; then
        sudo tee /etc/pam.d/polkit-1 > /dev/null << 'EOFPAM'
#%PAM-1.0
auth       required   pam_env.so readenv=1 user_readenv=0
auth       required   pam_env.so readenv=1 envfile=/etc/default/locale user_readenv=0
@include common-auth
@include common-account
@include common-session-noninteractive
EOFPAM
    fi

    log_ok "Session configured with $compositor"
}

# ============ СЕРВИСЫ ============
enable_services() {
    log_info "Enabling services..."
    systemctl --user enable pipewire pipewire-pulse wireplumber 2>/dev/null || true
    command -v systemctl >/dev/null && {
        sudo systemctl enable lightdm 2>/dev/null || true
        sudo systemctl enable --now NetworkManager 2>/dev/null || true
        sudo systemctl enable --now bluetooth 2>/dev/null || true
        sudo systemctl enable --now rtkit-daemon 2>/dev/null || true
        sudo systemctl enable --now polkit 2>/dev/null || true
    }
    log_ok "Services enabled"
}

# ============ ИТОГ ============
print_summary() {
    echo ""
    echo -e "${GREEN}═══════════════════════════════════════════════${NC}"
    echo -e "${GREEN}  $(t success)${NC}"
    echo -e "${GREEN}═══════════════════════════════════════════════${NC}"
    echo ""
    echo -e "${CYAN}$(t what_next)${NC}"
    echo "  $(t step1)"
    echo "  $(t step2)"
    echo "  $(t step3)"
    echo ""
    echo -e "${GREEN}$(t thanks)${NC}"
}

# ============ УДАЛЕНИЕ ============
uninstall_nede() {
    log_info "Uninstalling NeDE..."
    sudo rm -f /usr/local/bin/nedepanel
    sudo rm -f /usr/local/bin/nedesktop
    sudo rm -f /usr/local/bin/nedess
    sudo rm -f /usr/local/bin/nedeuac
    sudo rm -f /usr/local/bin/nedelauncher
    sudo rm -f /usr/local/bin/nedeosd /usr/local/bin/nedesettings
    sudo rm -f /usr/local/bin/nedeterminal /usr/local/bin/nede-wallpaper
    sudo rm -f /usr/share/applications/nedesettings.desktop /usr/share/applications/nedeterminal.desktop
    sudo make -C po uninstall LOCALEDIR=/usr/local/share/locale >/dev/null 2>&1 || true
    sudo rm -f /usr/local/bin/nepad
    sudo rm -f /usr/local/bin/necompositor
    sudo rm -rf /usr/local/lib/necompositor
    sudo rm -f /usr/share/wayland-sessions/nede.desktop
    run_ldconfig
    log_ok "$(t uninstalled)"
}

# ============ ПРОВЕРКА И СБОРКА БАНДЛА ============
# Да/нет. $1 - ключ сообщения-приглашения, $2 - ответ по Enter (y|n).
# Без терминала всегда "нет" (return 1): ничего долгого и необратимого без спроса.
ask_yn() {
    local def="$2" ans
    [ -t 0 ] || return 1
    read -r -p "$(t "$1")" ans
    case "${ans:-$def}" in [YyДд1]*|是) return 0 ;; *) return 1 ;; esac
}

# Пробный запуск бандла из compositor/ ДО установки: стартует ли он на этой системе
# (версия glibc, libinput, недостающие библиотеки). Причина пишется в PROBE_ERR.
PROBE_ERR=""
probe_bundle() {
    PROBE_ERR=""
    if [ ! -f "$BUNDLE_DIR/bin/necompositor" ]; then
        PROBE_ERR="compositor/bin/necompositor"
        return 1
    fi
    chmod +x "$BUNDLE_DIR/bin/necompositor" 2>/dev/null || true
    local out rc=0
    out="$(LD_LIBRARY_PATH="$BUNDLE_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
           timeout 10 "$BUNDLE_DIR/bin/necompositor" --version 2>&1)" || rc=$?
    if [ "$rc" -ne 0 ]; then
        PROBE_ERR="$(printf '%s' "$out" | head -n1)"
        [ -n "$PROBE_ERR" ] || PROBE_ERR="exit code $rc"
        return 1
    fi
    return 0
}

build_bundle_locally() {
    [ -f "$SCRIPT_DIR/scripts/build-necompositor.sh" ] || return 1
    log_info "$(t probe_building)"
    bash "$SCRIPT_DIR/scripts/build-necompositor.sh" --install-deps || return 1
    NECOMPOSITOR_VERSION="$(tr -d '[:space:]' 2>/dev/null < "$BUNDLE_DIR/VERSION" || true)"
    [ -n "$NECOMPOSITOR_VERSION" ] || NECOMPOSITOR_VERSION="0.1.0"
    probe_bundle
}

# 0 - бандл можно ставить; 1 - нельзя (тогда сессия пойдёт на labwc из дистрибутива)
prepare_bundle() {
    if [ "$FORCE_BUILD" = 1 ]; then
        build_bundle_locally || { log_warn "$(t probe_build_failed)"; log_warn "$(t probe_skip)"; return 1; }
        return 0
    fi
    if probe_bundle; then
        # Бандл запускается, но это старый 0.1.x: без терминала ставим как есть (с предупреждением
        # из check_bundle_current), с терминалом предлагаем собрать новый.
        if bundle_is_old && [ -f "$SCRIPT_DIR/scripts/build-necompositor.sh" ]; then
            # shellcheck disable=SC2059
            if [ -t 0 ] && read -r -p "$(printf "$(t bundle_old_ask)" "$NECOMPOSITOR_VERSION")" ans \
                    && case "${ans:-y}" in [YyДд1]*|是) true ;; *) false ;; esac; then
                build_bundle_locally && return 0
                log_warn "$(t probe_build_failed)"
            fi
        fi
        return 0
    fi

    # shellcheck disable=SC2059
    log_warn "$(printf "$(t probe_fail)" "$PROBE_ERR")"
    if [ -f "$SCRIPT_DIR/scripts/build-necompositor.sh" ] && ask_yn probe_build_ask y; then
        build_bundle_locally && return 0
        log_warn "$(t probe_build_failed)"
    fi
    log_warn "$(t probe_skip)"
    return 1
}

# Анимации: по умолчанию включены; на скромном железе предлагаем выключить
configure_animations() {
    [ "$NECO_OK" = "1" ] || return 0
    local envf="$HOME/.config/necompositor/environment" off=0
    mkdir -p "$(dirname "$envf")"

    if [ "$NO_ANIMATIONS" = 1 ]; then
        sed -i '/^[[:space:]]*NECO_ANIMATIONS=/d' "$envf" 2>/dev/null || true
        off=1
    elif grep -q -E '^[[:space:]]*NECO_ANIMATIONS=' "$envf" 2>/dev/null; then
        return 0                                   # пользователь уже решил сам
    elif [ -t 0 ]; then
        local threads mem
        threads="$(nproc 2>/dev/null || echo 4)"
        mem="$(awk '/^MemTotal:/ {printf "%d", $2/1024}' /proc/meminfo 2>/dev/null || echo 4096)"
        if [ "$threads" -le 2 ] || [ "$mem" -lt 3000 ]; then
            # shellcheck disable=SC2059
            log_info "$(printf "$(t anim_weak)" "$threads" "$mem")"
            ask_yn anim_ask_n n || off=1
        else
            ask_yn anim_ask_y y || off=1
        fi
    fi

    if [ "$off" = 1 ]; then
        [ -s "$envf" ] && [ -n "$(tail -c1 "$envf")" ] && echo >> "$envf"
        echo "NECO_ANIMATIONS=off" >> "$envf"
        # shellcheck disable=SC2059
        log_ok "$(printf "$(t anim_off_set)" "$envf")"
    fi
    return 0
}

# ============ ГЛАВНАЯ ============
main() {
    local action=""
    for arg in "$@"; do
        case "$arg" in
            --lang=*)    LANG_CODE="${arg#*=}" ;;
            --help|-h)   action="help" ;;
            --uninstall) action="uninstall" ;;
            --build-compositor) FORCE_BUILD=1 ;;
            --no-animations)    NO_ANIMATIONS=1 ;;
        esac
    done

    [ "$action" != "help" ] && [ -z "$LANG_CODE" ] && choose_language
    [ -z "$LANG_CODE" ] && detect_lang
    [ "$action" != "help" ] && check_privileges

    case "$action" in
        uninstall)
            print_logo
            uninstall_nede
            exit 0
            ;;
        help)
            cat << EOF
$(t title)
Usage: ./install.sh [OPTION]
  --lang=CODE      en | ru | zh
  --uninstall      Remove NeDE
  --build-compositor  Build NeCompositor locally (scripts/build-necompositor.sh) instead of using the bundled binary
  --no-animations  Turn NeCompositor animations off (NECO_ANIMATIONS=off)
  --help           Show this help
EOF
            exit 0
            ;;
    esac

    print_logo
    detect_distro
    warn_if_session_running
    install_deps
    install_compositor_runtime_deps
    # Сначала проверяем, что бандл вообще запускается здесь (иначе не трогаем рабочую установку)
    if prepare_bundle; then
        check_bundle_current
        check_libinput_version
        if install_necompositor_bundle; then
            ensure_compositor_libs && NECO_OK=1
        fi
    fi
    build_nede
    install_nede
    install_session_files
    configure_animations
    enable_services
    print_summary
}

main "$@"
