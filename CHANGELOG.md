# Changelog

## [0.1.0] - 2026-09-13

### Added
- **NedePanel** — панель задач с индикаторами
- **NeDE Launcher** — лаунчер в стиле Windows 11
- **NeDE Desktop** — рабочий стол с иконками
- **NeDE ScreenShot** — скриншотер
- **NeDE UAC** — Polkit-агент
- **LightDM integration** — сессия "NeDE"
- **PipeWire support** — звук
- **NetworkManager support** — сеть

### Technical
- Чистая сборка без warnings
- ~142 KB бинарников
- ~100 MB RAM
- Модульная архитектура

## [Unreleased]

### Added
- **NeDE Settings** (`nedesettings`) — оформление окон и Alt+Tab, раскладки клавиатуры, настройки OSD, выбор языка
- **NeDE OSD** (`nedeosd`) — всплывашки громкости / яркости / микрофона; без демона, запускается по клавише
- **Локализация** — gettext-каталоги (`po/`), языки: ru, uk, de, zh_CN (+ en по умолчанию); читаются без зависимости от системных локалей
- `common/nede-common.h` — общий конфиг `~/.config/nede/nede.conf` и i18n
- Медиа-клавиши в `config/labwc/rc.xml` → `nedeosd`

### Planned for 0.2.0
- NeDE Lock — блокировщик экрана
- Перевод панели, рабочего стола и UAC на `_()`
- NeDE Settings — центр настроек
- Система уведомлений
