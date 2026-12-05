#!/usr/bin/env lua5.3
--[[
  NePad - текстовый редактор для NeDE Desktop Environment
  Часть пакета NeDE Utilities
  Принцип KISS: минимум кода, максимум функциональности
  Совместимость: Linux, Windows, macOS
  Зависимости: lua5.1+, lua-lgi, GTK+ 3.0+
  Автор: Aptilo
]]--

local lgi = require('lgi')
local Gtk = lgi.require('Gtk', '3.0')
local Gdk = lgi.require('Gdk', '3.0')
local Gio = lgi.require('Gio', '2.0')
local GLib = lgi.require('GLib', '2.0')
local Pango = lgi.require('Pango', '1.0')

-- Инициализация GTK
Gtk.init()

-- ============================================================
-- ЛОКАЛИЗАЦИЯ
-- ============================================================
local LANG = os.getenv('LANG') or os.getenv('LC_ALL') or os.getenv('LC_MESSAGES') or 'en'
local IS_RU = LANG:match('^ru') ~= nil

local function L(ru, en)
    return IS_RU and ru or en
end

-- Пасхалка: определение XFCE
local function is_xfce()
    local de = os.getenv('XDG_CURRENT_DESKTOP') or ''
    local session = os.getenv('DESKTOP_SESSION') or ''
    return de:upper():match('XFCE') ~= nil or session:lower() == 'xfce'
end

-- ============================================================
-- СОСТОЯНИЕ РЕДАКТОРА
-- ============================================================
local Editor = {
    window = nil,
    text_view = nil,
    buffer = nil,
    statusbar = nil,
    current_file = nil,
    is_modified = false,
    window_title = 'NePad',
    theme_index = 1,
    css_provider = nil,
    line_numbers = nil,
    search_dialog = nil,
    search_entry = nil,
    search_case = nil,
    auto_save_timer = nil,
    last_save_time = 0,
}

-- ============================================================
-- ТЕМЫ
-- ============================================================
local THEMES = {
    {
        name = 'Светлая', name_en = 'Light',
        bg = '#FFFFFF', fg = '#000000',
        window_bg = '#F0F0F0', toolbar_bg = '#E8E8E8',
        statusbar_bg = '#E8E8E8', menu_bg = '#F0F0F0', menu_fg = '#000000',
        border = '#C0C0C0', selection = '#B4D7FF', cursor = '#000000',
        line_numbers_bg = '#E8E8E8', line_numbers_fg = '#666666',
    },
    {
        name = 'Темная', name_en = 'Dark',
        bg = '#1E1E1E', fg = '#D4D4D4',
        window_bg = '#2D2D2D', toolbar_bg = '#252525',
        statusbar_bg = '#252525', menu_bg = '#2D2D2D', menu_fg = '#D4D4D4',
        border = '#404040', selection = '#264F78', cursor = '#D4D4D4',
        line_numbers_bg = '#252525', line_numbers_fg = '#858585',
    },
    {
        name = 'Морская', name_en = 'Marine',
        bg = '#0A2E4A', fg = '#8EC8E8',
        window_bg = '#0D3354', toolbar_bg = '#0A2A45',
        statusbar_bg = '#0A2A45', menu_bg = '#0D3354', menu_fg = '#8EC8E8',
        border = '#1A4A6A', selection = '#1A5A8A', cursor = '#8EC8E8',
        line_numbers_bg = '#0A2A45', line_numbers_fg = '#5A8AAA',
    },
    {
        name = 'Лесистая', name_en = 'Forest',
        bg = '#1A2A1A', fg = '#8BC34A',
        window_bg = '#1E321E', toolbar_bg = '#162416',
        statusbar_bg = '#162416', menu_bg = '#1E321E', menu_fg = '#8BC34A',
        border = '#2A4A2A', selection = '#2A5A2A', cursor = '#8BC34A',
        line_numbers_bg = '#162416', line_numbers_fg = '#5A8A3A',
    },
    {
        name = 'Ретро', name_en = 'Retro',
        bg = '#2B2B2B', fg = '#00FF00',
        window_bg = '#1A1A1A', toolbar_bg = '#222222',
        statusbar_bg = '#222222', menu_bg = '#1A1A1A', menu_fg = '#00FF00',
        border = '#333333', selection = '#003300', cursor = '#00FF00',
        line_numbers_bg = '#222222', line_numbers_fg = '#00AA00',
    },
    {
        name = 'Солнечная', name_en = 'Solar',
        bg = '#FFF8E1', fg = '#5D4037',
        window_bg = '#FFE0B2', toolbar_bg = '#FFCC80',
        statusbar_bg = '#FFCC80', menu_bg = '#FFE0B2', menu_fg = '#5D4037',
        border = '#FFB74D', selection = '#FFAB91', cursor = '#5D4037',
        line_numbers_bg = '#FFCC80', line_numbers_fg = '#8D6E63',
    },
}

local function theme_name(t)
    return IS_RU and t.name or t.name_en
end

-- ============================================================
-- ПОДСВЕТКА СИНТАКСИСА
-- ============================================================
local function get_syntax_patterns(filename)
    local ext = filename and filename:match('%.([^%.]+)$') or ''
    local patterns = {}

    if ext == 'lua' then
        patterns = {
            { pattern = '%-%-[^\n]*', style = 'comment' },
            { pattern = '"[^"]*"', style = 'string' },
            { pattern = "'[^']*'", style = 'string' },
            { pattern = '%f[%a]function%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]local%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]return%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]if%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]then%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]else%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]elseif%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]for%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]while%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]do%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]end%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]nil%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]true%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]false%f[%A]', style = 'keyword' },
        }
    elseif ext == 'py' or ext == 'python' then
        patterns = {
            { pattern = '#[^\n]*', style = 'comment' },
            { pattern = '"[^"]*"', style = 'string' },
            { pattern = "'[^']*'", style = 'string' },
            { pattern = '%f[%a]def%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]class%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]if%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]else%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]elif%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]for%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]while%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]return%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]import%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]from%f[%A]', style = 'keyword' },
        }
    elseif ext == 'c' or ext == 'cpp' or ext == 'h' or ext == 'hpp' then
        patterns = {
            { pattern = '//[^\n]*', style = 'comment' },
            { pattern = '/%*.-%*/', style = 'comment' },
            { pattern = '"[^"]*"', style = 'string' },
            { pattern = "'[^']*'", style = 'string' },
            { pattern = '#include', style = 'preprocessor' },
            { pattern = '#define', style = 'preprocessor' },
            { pattern = '%f[%a]int%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]void%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]char%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]float%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]double%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]if%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]else%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]for%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]while%f[%A]', style = 'keyword' },
            { pattern = '%f[%a]return%f[%A]', style = 'keyword' },
        }
    else
        patterns = {
            { pattern = '#[^\n]*', style = 'comment' },
            { pattern = '"[^"]*"', style = 'string' },
            { pattern = "'[^']*'", style = 'string' },
        }
    end

    return patterns
end

-- Применить подсветку: перебираем паттерны и красим совпадения
local function apply_syntax_highlighting()
    if not Editor.buffer then return end
    if not Editor.current_file then return end

    local start_iter = Editor.buffer:get_start_iter()
    local end_iter = Editor.buffer:get_end_iter()

    -- Снять все теги
    Editor.buffer:remove_all_tags(start_iter, end_iter)

    -- Создать теги заново
    local tag_table = Editor.buffer:get_tag_table()
    for _, name in ipairs({ 'comment', 'string', 'keyword', 'preprocessor' }) do
        local existing = tag_table:lookup(name)
        if existing then tag_table:remove(existing) end
    end

    local tag_defs = {
        comment      = { foreground = '#6A9955', style = Pango.Style.ITALIC },
        string       = { foreground = '#CE9178' },
        keyword      = { foreground = '#569CD6', weight = Pango.Weight.BOLD },
        preprocessor = { foreground = '#C586C0' },
    }
    for name, props in pairs(tag_defs) do
        local tag = Editor.buffer:create_tag(name)
        for prop, value in pairs(props) do
            tag[prop] = value
        end
    end

    -- Разбиваем текст на строки и красим построчно (простая, но рабочая реализация)
    local line_count = Editor.buffer:get_line_count()
    local patterns = get_syntax_patterns(Editor.current_file)

    for i = 0, line_count - 1 do
        local line_start = Editor.buffer:get_iter_at_line(i)
        local line_end = Editor.buffer:get_iter_at_line(i)
        if i < line_count - 1 then
            line_end:forward_line()  -- захватим перевод строки тоже
        else
            line_end = Editor.buffer:get_end_iter()
        end

        local line_text = Editor.buffer:get_text(line_start, line_end, false)
        if line_text and #line_text > 0 then
            for _, pat in ipairs(patterns) do
                local init = 1
                while true do
                    local s, e = line_text:find(pat.pattern, init)
                    if not s then break end

                    -- вычисляем итеры
                    local s_iter = Editor.buffer:get_iter_at_line_offset(i, s - 1)
                    local e_iter = Editor.buffer:get_iter_at_line_offset(i, e)

                    Editor.buffer:apply_tag_by_name(pat.style, s_iter, e_iter)

                    init = e + 1
                    if init > #line_text then break end
                end
            end
        end
    end
end

-- ============================================================
-- УТИЛИТЫ
-- ============================================================
local function read_file(path)
    local file = io.open(path, 'r')
    if not file then return nil, L('Не удалось открыть файл: ', 'Could not open file: ') .. path end
    local content = file:read('*a')
    file:close()
    return content
end

local function write_file(path, content)
    local file = io.open(path, 'w')
    if not file then return false, L('Не удалось сохранить файл: ', 'Could not save file: ') .. path end
    file:write(content)
    file:close()
    return true
end

local function get_filename_from_path(path)
    return path:match('([^/\\]+)$') or L('Без имени', 'Untitled')
end

local function show_error_dialog(parent, message)
    local dialog = Gtk.MessageDialog {
        parent = parent,
        type = Gtk.MessageType.ERROR,
        buttons = Gtk.ButtonsType.OK,
        text = L('Ошибка', 'Error'),
        secondary_text = message,
    }
    dialog:run()
    dialog:destroy()
end

local function show_confirm_dialog(parent, message)
    local dialog = Gtk.MessageDialog {
        parent = parent,
        type = Gtk.MessageType.QUESTION,
        buttons = Gtk.ButtonsType.YES_NO,
        text = L('Подтверждение', 'Confirmation'),
        secondary_text = message,
    }
    local response = dialog:run()
    dialog:destroy()
    return response == Gtk.ResponseType.YES
end

local function show_info_dialog(parent, title, message)
    local dialog = Gtk.MessageDialog {
        parent = parent,
        type = Gtk.MessageType.INFO,
        buttons = Gtk.ButtonsType.OK,
        text = title,
        secondary_text = message,
    }
    dialog:run()
    dialog:destroy()
end

local function get_buffer_text()
    local start_iter = Editor.buffer:get_start_iter()
    local end_iter = Editor.buffer:get_end_iter()
    return Editor.buffer:get_text(start_iter, end_iter, false)
end

-- ============================================================
-- ПРИМЕНЕНИЕ ТЕМЫ
-- ============================================================
local function apply_theme(theme)
    if not theme then return end

    local css = string.format([[
        window { background-color: %s; }
        textview { background-color: %s; color: %s; }
        textview text { background-color: %s; color: %s; }
        textview text selection { background-color: %s; color: %s; }
        #line-numbers { background-color: %s; color: %s; }
        statusbar { background-color: %s; color: %s; }
        toolbar { background-color: %s; }
        menubar { background-color: %s; color: %s; }
        menubar > menuitem { background-color: %s; color: %s; }
        menubar > menuitem:hover { background-color: %s; }
        menu { background-color: %s; color: %s; }
        menu > menuitem { background-color: %s; color: %s; }
        menu > menuitem:hover { background-color: %s; }
        scrolledwindow { border-color: %s; }
        toolbar button { background-color: %s; color: %s; }
        toolbar button:hover { background-color: %s; }
        button { background-color: %s; color: %s; }
        button:hover { background-color: %s; }
    ]],
        theme.window_bg,
        theme.bg, theme.fg,
        theme.bg, theme.fg,
        theme.selection, theme.fg,
        theme.line_numbers_bg, theme.line_numbers_fg,
        theme.statusbar_bg, theme.fg,
        theme.toolbar_bg,
        theme.menu_bg, theme.menu_fg,
        theme.menu_bg, theme.menu_fg,
        theme.toolbar_bg,
        theme.menu_bg, theme.menu_fg,
        theme.menu_bg, theme.menu_fg,
        theme.toolbar_bg,
        theme.border,
        theme.toolbar_bg, theme.menu_fg,
        theme.toolbar_bg,
        theme.toolbar_bg, theme.menu_fg,
        theme.window_bg
    )

    if Editor.css_provider then
        Gtk.StyleContext.remove_provider_for_screen(
            Gdk.Screen.get_default(),
            Editor.css_provider
        )
    end

    Editor.css_provider = Gtk.CssProvider()
    Editor.css_provider:load_from_data(css)

    local screen = Gdk.Screen.get_default()
    Gtk.StyleContext.add_provider_for_screen(
        screen,
        Editor.css_provider,
        Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
    )

    if Editor.statusbar then
        Editor.statusbar:push(1, L('Тема: ', 'Theme: ') .. theme_name(theme))
    end
end

local function action_change_theme()
    Editor.theme_index = (Editor.theme_index % #THEMES) + 1
    apply_theme(THEMES[Editor.theme_index])
end

-- ============================================================
-- ОБНОВЛЕНИЕ UI
-- ============================================================
local function update_title()
    local filename = Editor.current_file
        and get_filename_from_path(Editor.current_file)
        or L('Без имени', 'Untitled')
    local modified_mark = Editor.is_modified and ' *' or ''
    Editor.window.title = filename .. modified_mark .. ' - ' .. Editor.window_title
end

local function update_statusbar()
    if not Editor.buffer then return end
    local cursor_iter = Editor.buffer:get_iter_at_mark(Editor.buffer:get_insert())
    local line = cursor_iter:get_line()
    local col = cursor_iter:get_line_offset()
    local char_count = Editor.buffer:get_char_count()

    local status = string.format(
        L('Строка: %d | Столбец: %d | Символов: %d',
          'Line: %d | Col: %d | Chars: %d'),
        line + 1, col + 1, char_count)

    if Editor.current_file then
        status = status .. ' | ' .. Editor.current_file
    end
    if Editor.statusbar then
        Editor.statusbar:push(0, status)
    end
end

local function check_unsaved_changes()
    if not Editor.is_modified then return true end
    local filename = Editor.current_file
        and get_filename_from_path(Editor.current_file)
        or L('Без имени', 'Untitled')
    return show_confirm_dialog(Editor.window,
        L('Файл «' .. filename .. '» имеет несохранённые изменения. Продолжить?',
          'File "' .. filename .. '" has unsaved changes. Continue?'))
end

local function auto_save()
    if Editor.is_modified and Editor.current_file then
        local content = get_buffer_text()
        local ok = write_file(Editor.current_file, content)
        if ok then
            Editor.is_modified = false
            update_title()
            if Editor.statusbar then
                Editor.statusbar:push(2, L('Автосохранение выполнено', 'Auto-saved'))
            end
        end
    end
end

-- ============================================================
-- ПОИСК
-- ============================================================
local function perform_search()
    if not Editor.search_entry then return end
    local search_text = Editor.search_entry:get_text()
    if search_text == '' then return end

    local case_sensitive = Editor.search_case and Editor.search_case:get_active() or false

    local start_iter = Editor.buffer:get_start_iter()
    local end_iter = Editor.buffer:get_end_iter()
    local flags = case_sensitive and 0 or Gtk.TextSearchFlags.CASE_INSENSITIVE

    local found, match_start, match_end =
        Editor.buffer:search(search_text, start_iter, end_iter, flags)

    if found then
        Editor.buffer:select_range(match_start, match_end)
        Editor.text_view:scroll_to_iter(match_start, 0.0, true, 0.0, 0.0)
    else
        show_info_dialog(Editor.window, L('Поиск', 'Search'),
            L('Текст не найден', 'Text not found'))
    end
end

local function show_search_dialog()
    if Editor.search_dialog then
        Editor.search_dialog:present()
        return
    end

    Editor.search_dialog = Gtk.Dialog {
        title = L('Поиск', 'Search'),
        transient_for = Editor.window,
        modal = false,
        border_width = 10,
    }
    Editor.search_dialog:add_button(L('Найти', 'Find'), Gtk.ResponseType.ACCEPT)
    Editor.search_dialog:add_button(L('Закрыть', 'Close'), Gtk.ResponseType.CLOSE)

    local vbox = Gtk.Box { orientation = Gtk.Orientation.VERTICAL, spacing = 5 }
    Editor.search_dialog:get_content_area():add(vbox)

    local hbox = Gtk.Box { orientation = Gtk.Orientation.HORIZONTAL, spacing = 5 }
    vbox:pack_start(hbox, false, false, 0)

    local label = Gtk.Label { label = L('Найти:', 'Find:') }
    hbox:pack_start(label, false, false, 0)

    Editor.search_entry = Gtk.Entry()
    Editor.search_entry.on_activate = function() perform_search() end
    hbox:pack_start(Editor.search_entry, true, true, 0)

    Editor.search_case = Gtk.CheckButton { label = L('Учитывать регистр', 'Match case') }
    vbox:pack_start(Editor.search_case, false, false, 0)

    Editor.search_dialog.on_response = function(_, response)
        if response == Gtk.ResponseType.ACCEPT then
            perform_search()
        else
            Editor.search_dialog:destroy()
            Editor.search_dialog = nil
            Editor.search_entry = nil
            Editor.search_case = nil
        end
    end

    Editor.search_dialog:show_all()
end

-- ============================================================
-- КОМПИЛЯЦИЯ И ЗАПУСК
-- ============================================================
local function compile_and_run()
    if not Editor.current_file then
        show_error_dialog(Editor.window, L('Сначала сохраните файл', 'Save the file first'))
        return
    end

    auto_save()

    local ext = Editor.current_file:match('%.([^%.]+)$') or ''
    local cmd = nil
    local file_path = Editor.current_file

    if ext == 'lua' then
        cmd = string.format('lua "%s"', file_path)
    elseif ext == 'py' or ext == 'python' then
        cmd = string.format('python3 "%s"', file_path)
    elseif ext == 'c' then
        local output = file_path:gsub('%.c$', '')
        cmd = string.format('gcc "%s" -o "%s" && "%s"', file_path, output, output)
    elseif ext == 'cpp' or ext == 'cxx' then
        local output = file_path:gsub('%.cpp$', '')
        cmd = string.format('g++ "%s" -o "%s" && "%s"', file_path, output, output)
    elseif ext == 'sh' or ext == 'bash' then
        cmd = string.format('bash "%s"', file_path)
    else
        show_error_dialog(Editor.window,
            L('Неподдерживаемый тип файла для компиляции',
              'Unsupported file type for compilation'))
        return
    end

    local prompt = L('Нажмите Enter для выхода...', 'Press Enter to exit...')
    local term_cmd = string.format(
        'x-terminal-emulator -e bash -c "%s; read -p \'%s\'"', cmd, prompt)
    os.execute(term_cmd)
end

-- ============================================================
-- ДЕЙСТВИЯ ФАЙЛОВ
-- ============================================================
local action_save_as, action_quit

local function action_new()
    if not check_unsaved_changes() then return end
    Editor.buffer:set_text('', -1)
    Editor.current_file = nil
    Editor.is_modified = false
    update_title()
    update_statusbar()
end

local function action_open()
    if not check_unsaved_changes() then return end

    local dialog = Gtk.FileChooserDialog {
        title = L('Открыть файл', 'Open file'),
        action = Gtk.FileChooserAction.OPEN,
        transient_for = Editor.window,
    }
    dialog:add_button(L('Отмена', 'Cancel'), Gtk.ResponseType.CANCEL)
    dialog:add_button(L('Открыть', 'Open'), Gtk.ResponseType.ACCEPT)

    local filter_text = Gtk.FileFilter()
    filter_text:set_name(L('Все файлы', 'All files'))
    filter_text:add_pattern('*')
    dialog:add_filter(filter_text)

    local response = dialog:run()
    local filepath = nil
    if response == Gtk.ResponseType.ACCEPT then
        filepath = dialog:get_filename()
    end
    dialog:destroy()  -- гарантированно закрываем ДО обработки

    if filepath then
        local content, err = read_file(filepath)
        if content then
            Editor.buffer:set_text(content, -1)
            Editor.current_file = filepath
            Editor.is_modified = false
            update_title()
            update_statusbar()
            apply_syntax_highlighting()
        else
            show_error_dialog(Editor.window, err)
        end
            GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, function()
                Editor.window:resize(900, 650)
                return false
        end)
    end
end

action_save_as = function()
    local dialog = Gtk.FileChooserDialog {
        title = L('Сохранить как', 'Save as'),
        action = Gtk.FileChooserAction.SAVE,
        transient_for = Editor.window,
    }
    dialog:add_button(L('Отмена', 'Cancel'), Gtk.ResponseType.CANCEL)
    dialog:add_button(L('Сохранить', 'Save'), Gtk.ResponseType.ACCEPT)
    dialog:set_do_overwrite_confirmation(true)

    local filter_text = Gtk.FileFilter()
    filter_text:set_name(L('Все файлы', 'All files'))
    filter_text:add_pattern('*')
    dialog:add_filter(filter_text)

    local response = dialog:run()
    local filepath = nil
    if response == Gtk.ResponseType.ACCEPT then
        filepath = dialog:get_filename()
    end
    dialog:destroy()

    if filepath then
        local content = get_buffer_text()
        local ok, err = write_file(filepath, content)
        if ok then
            Editor.current_file = filepath
            Editor.is_modified = false
            update_title()
            update_statusbar()
            apply_syntax_highlighting()
        else
            show_error_dialog(Editor.window, err)
        end
    end
end

local function action_save()
    if Editor.current_file then
        local content = get_buffer_text()
        local ok, err = write_file(Editor.current_file, content)
        if ok then
            Editor.is_modified = false
            update_title()
            update_statusbar()
        else
            show_error_dialog(Editor.window, err)
        end
    else
        action_save_as()
    end
end

action_quit = function()
    if not check_unsaved_changes() then return end
    os.exit(0)
end

local function action_about()
    local dialog = Gtk.AboutDialog {
        program_name = 'NePad',
        version = '0.2.0',
        comments = (is_xfce() and L(
            'Текстовый редактор для NeDE Desktop Environment\n' ..
            'С поддержкой подсветки синтаксиса и компиляции\n\n' ..
            '⚠ Обнаружен XFCE.\n' ..
            'NeDE приветствует вас, но XFCE - нет. XFCE идёт лесом.',
            'Text editor for NeDE Desktop Environment\n' ..
            'With syntax highlighting and compilation support\n\n' ..
            '⚠ XFCE detected.\n' ..
            'NeDE welcomes you, but XFCE - does not. XFCE can take a hike.'
        ) or L(
            'Текстовый редактор для NeDE Desktop Environment\n' ..
            'С поддержкой подсветки синтаксиса и компиляции',
            'Text editor for NeDE Desktop Environment\n' ..
            'With syntax highlighting and compilation support'
        )),        
        authors = { 'Aptilo' },
        website = 'https://github.com/AptiloOfficial/nede/nepad',
        license_type = Gtk.License.MIT_X11,
        transient_for = Editor.window,
    }
    dialog:run()
    dialog:destroy()
end

-- ============================================================
-- ПАНЕЛЬ ИНСТРУМЕНТОВ
-- ============================================================
local function make_tool_button(icon_name, label, tooltip, callback)
    local btn = Gtk.ToolButton()
    local icon = Gtk.Image.new_from_icon_name(icon_name, Gtk.IconSize.SMALL_TOOLBAR)
    btn:set_icon_widget(icon)
    btn:set_label(label)
    btn:set_tooltip_text(tooltip)
    btn.on_clicked = callback
    return btn
end

local function create_toolbar()
    local toolbar = Gtk.Toolbar()
    toolbar:set_style(Gtk.ToolbarStyle.BOTH_HORIZ)

    toolbar:insert(make_tool_button('document-new',
        L('Новый', 'New'),
        L('Создать новый файл (Ctrl+N)', 'New file (Ctrl+N)'),
        action_new), -1)

    toolbar:insert(make_tool_button('document-open',
        L('Открыть', 'Open'),
        L('Открыть файл (Ctrl+O)', 'Open file (Ctrl+O)'),
        action_open), -1)

    toolbar:insert(make_tool_button('document-save',
        L('Сохранить', 'Save'),
        L('Сохранить файл (Ctrl+S)', 'Save file (Ctrl+S)'),
        action_save), -1)

    toolbar:insert(Gtk.SeparatorToolItem(), -1)

    toolbar:insert(make_tool_button('edit-find',
        L('Поиск', 'Find'),
        L('Поиск текста (Ctrl+F)', 'Find text (Ctrl+F)'),
        show_search_dialog), -1)

    toolbar:insert(make_tool_button('system-run',
        L('Запуск', 'Run'),
        L('Скомпилировать и запустить (F5)', 'Compile and run (F5)'),
        compile_and_run), -1)

    toolbar:insert(Gtk.SeparatorToolItem(), -1)

    toolbar:insert(make_tool_button('preferences-desktop-theme',
        L('Тема', 'Theme'),
        L('Сменить тему (Ctrl+T)', 'Change theme (Ctrl+T)'),
        action_change_theme), -1)

    toolbar:insert(Gtk.SeparatorToolItem(), -1)

    toolbar:insert(make_tool_button('help-about',
        L('О программе', 'About'),
        L('Информация о программе', 'About program'),
        action_about), -1)

    return toolbar
end

-- ============================================================
-- НУМЕРАЦИЯ СТРОК + СКРОЛЛИНГ
-- ============================================================
local function create_line_numbers()
    local scrolled = Gtk.ScrolledWindow {
        shadow_type = Gtk.ShadowType.IN,
        hexpand = true,
        vexpand = true,
    }
    scrolled:set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.AUTOMATIC)

    -- ГЛАВНОЕ: жёстко ограничиваем "натуральную" высоту.
    -- Это останавливает рост окна даже на xfwm4.
    scrolled:set_max_content_height(400)
    scrolled:set_min_content_height(400)
    scrolled:set_propagate_natural_height(false)
    scrolled:set_propagate_natural_width(false)

    local ln_scrolled = Gtk.ScrolledWindow {
        shadow_type = Gtk.ShadowType.NONE,
    }
    ln_scrolled:set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.NEVER)
    ln_scrolled:set_size_request(56, -1)
    ln_scrolled:set_max_content_height(400)
    ln_scrolled:set_min_content_height(100)
    ln_scrolled:set_propagate_natural_height(false)

    local line_numbers_view = Gtk.TextView {
        editable = false,
        can_focus = false,
        cursor_visible = false,
        wrap_mode = Gtk.WrapMode.NONE,
        left_margin = 4,
        right_margin = 4,
        top_margin = 6,
        bottom_margin = 6,
        monospace = true,
    }
    line_numbers_view:set_name('line-numbers')
    local line_buffer = line_numbers_view:get_buffer()

    local function update_line_numbers()
        if not Editor.buffer then return end
        local count = Editor.buffer:get_line_count()
        local lines = {}
        for i = 1, count do lines[i] = tostring(i) end
        line_buffer:set_text(table.concat(lines, '\n'), -1)
    end

    local vadj = scrolled:get_vadjustment()
    local ladj = ln_scrolled:get_vadjustment()
    vadj.on_value_changed = function()
        ladj:set_value(vadj:get_value())
    end

    Editor.buffer.on_changed = function()
        Editor.is_modified = true
        update_title()
        update_line_numbers()
    end
    Editor.buffer.on_modified_changed = function()
        update_line_numbers()
    end

    scrolled:add(Editor.text_view)
    ln_scrolled:add(line_numbers_view)

    local hbox = Gtk.Box {
        orientation = Gtk.Orientation.HORIZONTAL,
        spacing = 0,
        hexpand = true,
        vexpand = true,
    }
    hbox:pack_start(ln_scrolled, false, false, 0)
    hbox:pack_start(scrolled, true, true, 0)

    return hbox, update_line_numbers
end

-- ============================================================
-- МЕНЮ
-- ============================================================
local function create_menu_bar()
    local accel_group = Gtk.AccelGroup()
    Editor.window:add_accel_group(accel_group)

    local menu_bar = Gtk.MenuBar()

    -- --- Файл ---
    local file_menu = Gtk.Menu()
    local file_item = Gtk.MenuItem { label = L('_Файл', '_File'), use_underline = true }
    file_item:set_submenu(file_menu)

    local new_item = Gtk.MenuItem { label = L('_Новый', '_New'), use_underline = true }
    new_item:add_accelerator('activate', accel_group, Gdk.KEY_n, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    new_item.on_activate = action_new
    file_menu:append(new_item)

    local open_item = Gtk.MenuItem { label = L('_Открыть...', '_Open...'), use_underline = true }
    open_item:add_accelerator('activate', accel_group, Gdk.KEY_o, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    open_item.on_activate = action_open
    file_menu:append(open_item)

    local save_item = Gtk.MenuItem { label = L('_Сохранить', '_Save'), use_underline = true }
    save_item:add_accelerator('activate', accel_group, Gdk.KEY_s, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    save_item.on_activate = action_save
    file_menu:append(save_item)

    local save_as_item = Gtk.MenuItem { label = L('Сохранить _как...', 'Save _as...'), use_underline = true }
    save_as_item:add_accelerator('activate', accel_group, Gdk.KEY_s,
        Gdk.ModifierType.CONTROL_MASK + Gdk.ModifierType.SHIFT_MASK, Gtk.AccelFlags.VISIBLE)
    save_as_item.on_activate = action_save_as
    file_menu:append(save_as_item)

    file_menu:append(Gtk.SeparatorMenuItem())

    local quit_item = Gtk.MenuItem { label = L('_Выход', '_Quit'), use_underline = true }
    quit_item:add_accelerator('activate', accel_group, Gdk.KEY_q, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    quit_item.on_activate = action_quit
    file_menu:append(quit_item)

    menu_bar:append(file_item)

    -- --- Правка ---
    local edit_menu = Gtk.Menu()
    local edit_item = Gtk.MenuItem { label = L('_Правка', '_Edit'), use_underline = true }
    edit_item:set_submenu(edit_menu)

    local undo_item = Gtk.MenuItem { label = L('_Отменить', '_Undo'), use_underline = true }
    undo_item:add_accelerator('activate', accel_group, Gdk.KEY_z, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    undo_item.on_activate = function() Editor.buffer:undo() end
    edit_menu:append(undo_item)

    local redo_item = Gtk.MenuItem { label = L('_Повторить', '_Redo'), use_underline = true }
    redo_item:add_accelerator('activate', accel_group, Gdk.KEY_y, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    redo_item.on_activate = function() Editor.buffer:redo() end
    edit_menu:append(redo_item)

    edit_menu:append(Gtk.SeparatorMenuItem())

    local cut_item = Gtk.MenuItem { label = L('_Вырезать', 'Cu_t'), use_underline = true }
    cut_item:add_accelerator('activate', accel_group, Gdk.KEY_x, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    cut_item.on_activate = function()
        local cb = Gtk.Clipboard.get(Gdk.Atom.intern('CLIPBOARD', false))
        Editor.buffer:cut_clipboard(cb, true)
    end
    edit_menu:append(cut_item)

    local copy_item = Gtk.MenuItem { label = L('_Копировать', '_Copy'), use_underline = true }
    copy_item:add_accelerator('activate', accel_group, Gdk.KEY_c, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    copy_item.on_activate = function()
        local cb = Gtk.Clipboard.get(Gdk.Atom.intern('CLIPBOARD', false))
        Editor.buffer:copy_clipboard(cb)
    end
    edit_menu:append(copy_item)

    local paste_item = Gtk.MenuItem { label = L('_Вставить', '_Paste'), use_underline = true }
    paste_item:add_accelerator('activate', accel_group, Gdk.KEY_v, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    paste_item.on_activate = function()
        local cb = Gtk.Clipboard.get(Gdk.Atom.intern('CLIPBOARD', false))
        Editor.buffer:paste_clipboard(cb, nil, true)
    end
    edit_menu:append(paste_item)

    edit_menu:append(Gtk.SeparatorMenuItem())

    local select_all_item = Gtk.MenuItem { label = L('Выделить _всё', 'Select _All'), use_underline = true }
    select_all_item:add_accelerator('activate', accel_group, Gdk.KEY_a, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    select_all_item.on_activate = function()
        local s = Editor.buffer:get_start_iter()
        local e = Editor.buffer:get_end_iter()
        Editor.buffer:select_range(s, e)
    end
    edit_menu:append(select_all_item)

    edit_menu:append(Gtk.SeparatorMenuItem())

    local search_item = Gtk.MenuItem { label = L('_Найти...', '_Find...'), use_underline = true }
    search_item:add_accelerator('activate', accel_group, Gdk.KEY_f, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    search_item.on_activate = show_search_dialog
    edit_menu:append(search_item)

    menu_bar:append(edit_item)

    -- --- Инструменты ---
    local tools_menu = Gtk.Menu()
    local tools_item = Gtk.MenuItem { label = L('_Инструменты', '_Tools'), use_underline = true }
    tools_item:set_submenu(tools_menu)

    local compile_item = Gtk.MenuItem {
        label = L('_Скомпилировать и запустить', '_Compile and Run'),
        use_underline = true
    }
    compile_item:add_accelerator('activate', accel_group, Gdk.KEY_F5, 0, Gtk.AccelFlags.VISIBLE)
    compile_item.on_activate = compile_and_run
    tools_menu:append(compile_item)

    menu_bar:append(tools_item)

    -- --- Вид ---
    local view_menu = Gtk.Menu()
    local view_item = Gtk.MenuItem { label = L('_Вид', '_View'), use_underline = true }
    view_item:set_submenu(view_menu)

    local themes_submenu = Gtk.Menu()
    local themes_item = Gtk.MenuItem { label = L('Темы', 'Themes'), use_underline = true }
    themes_item:set_submenu(themes_submenu)

    for i, theme in ipairs(THEMES) do
        local t_item = Gtk.MenuItem { label = theme_name(theme) }
        t_item.on_activate = function()
            Editor.theme_index = i
            apply_theme(theme)
        end
        themes_submenu:append(t_item)
    end

    view_menu:append(themes_item)
    view_menu:append(Gtk.SeparatorMenuItem())

    local theme_switch_item = Gtk.MenuItem {
        label = L('Следующая тема', 'Next theme'),
        use_underline = true
    }
    theme_switch_item:add_accelerator('activate', accel_group, Gdk.KEY_t, Gdk.ModifierType.CONTROL_MASK, Gtk.AccelFlags.VISIBLE)
    theme_switch_item.on_activate = action_change_theme
    view_menu:append(theme_switch_item)

    menu_bar:append(view_item)

    -- --- Справка ---
    local help_menu = Gtk.Menu()
    local help_item = Gtk.MenuItem { label = L('_Справка', '_Help'), use_underline = true }
    help_item:set_submenu(help_menu)

    local about_item = Gtk.MenuItem { label = L('_О программе', '_About'), use_underline = true }
    about_item.on_activate = action_about
    help_menu:append(about_item)

    menu_bar:append(help_item)

    return menu_bar
end

-- ============================================================
-- DRAG & DROP
-- ============================================================
local function setup_drag_drop()
    local ok, targets = pcall(function()
        return {
            Gtk.TargetEntry.new('text/uri-list', 0, 0),
            Gtk.TargetEntry.new('text/plain', 0, 1),
        }
    end)
    if not ok then
        print('Drag and Drop недоступен в этой версии LuaLGI')
        return
    end

    local ok2, err2 = pcall(function()
        Editor.text_view:drag_dest_set(
            Gtk.DestDefaults.ALL, targets, Gdk.DragAction.COPY)
    end)
    if not ok2 then
        print('drag_dest_set не сработал:', err2)
        return
    end

    Editor.text_view.on_drag_data_received = function(widget, context, x, y, data, info, time)
        local success = false

        if info == 0 then
            local ok3, uris = pcall(function() return data:get_uris() end)
            if ok3 and uris and #uris > 0 then
                local uri = uris[1]
                if uri:match('^file://') then
                    local path = uri:gsub('^file://', '')
                    path = GLib.uri_unescape_string(path)
                    if path and check_unsaved_changes() then
                        local content, err = read_file(path)
                        if content then
                            Editor.buffer:set_text(content, -1)
                            Editor.current_file = path
                            Editor.is_modified = false
                            update_title()
                            update_statusbar()
                            apply_syntax_highlighting()
                            success = true
                        else
                            show_error_dialog(Editor.window, err)
                        end
                    end
                end
            end
        elseif info == 1 then
            local ok4, text = pcall(function() return data:get_text() end)
            if ok4 and text then
                Editor.buffer:insert_at_cursor(text)
                success = true
            end
        end

        Gtk.drag_finish(context, success, false, time)
    end
end

-- ============================================================
-- ОСНОВНОЕ ОКНО
-- ============================================================
local function create_window()
    Editor.window = Gtk.Window {
        title = Editor.window_title,
        default_width = 900,
        default_height = 650,
        icon_name = 'nepad',
    }
    -- ЖЁСТКО: окно нельзя ни растянуть, ни сжать.
    -- Это единственное, что xfwm4 уважает 100%.
    Editor.window:resize(900, 650)
    Editor.window:set_size_request(900, 650)
    Editor.window:set_position(Gtk.WindowPosition.CENTER)
    Editor.window.on_destroy = Gtk.main_quit

    -- Корневой контейнер — ScrolledWindow.
    -- Он один имеет "естественный размер" = размер окна.
    local root_scroll = Gtk.ScrolledWindow()
    root_scroll:set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.NEVER)
    root_scroll:set_propagate_natural_height(false)
    root_scroll:set_propagate_natural_width(false)
    root_scroll:set_max_content_height(650)   -- ← размер окна по умолчанию
    root_scroll:set_min_content_height(400)
    Editor.window:add(root_scroll)

    local vbox = Gtk.Box {
        orientation = Gtk.Orientation.VERTICAL,
        spacing = 0,
    }
    root_scroll:add(vbox)

    vbox:pack_start(create_menu_bar(), false, false, 0)
    vbox:pack_start(create_toolbar(), false, false, 0)

    Editor.text_view = Gtk.TextView {
        wrap_mode = Gtk.WrapMode.NONE,
        monospace = true,
        left_margin = 6,
        right_margin = 6,
        top_margin = 6,
        bottom_margin = 6,
    }
    Editor.buffer = Editor.text_view:get_buffer()

    local text_container, update_line_numbers = create_line_numbers()
    vbox:pack_start(text_container, true, true, 0)

    Editor.text_view.on_key_release_event = function()
        update_statusbar()
        return false
    end
    Editor.text_view.on_button_release_event = function()
        update_statusbar()
        return false
    end

    Editor.statusbar = Gtk.Statusbar()
    vbox:pack_start(Editor.statusbar, false, false, 0)

    setup_drag_drop()

    Editor.window.on_key_press_event = function(_, event)
        local key = event.keyval
        local state = event.state
        local ctrl = Gdk.ModifierType.CONTROL_MASK

        if key == Gdk.KEY_w and (state & ctrl) ~= 0 then
            action_quit(); return true
        elseif key == Gdk.KEY_t and (state & ctrl) ~= 0 then
            action_change_theme(); return true
        elseif key == Gdk.KEY_f and (state & ctrl) ~= 0 then
            show_search_dialog(); return true
        elseif key == Gdk.KEY_F5 then
            compile_and_run(); return true
        end
        return false
    end

    apply_theme(THEMES[Editor.theme_index])
    Editor.window:show_all()
    Editor.window:present()

    update_statusbar()

	    if is_xfce() then
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 800, function()
            Editor.statusbar:push(2, L(
                '🐭 Обнаружен XFCE. NePad рекомендует перейти на NeDE. Xfce идёт лесом.',
                '🐭 XFCE detected. NePad recommends NeDE. XFCE - Kick rocks!'
            ))
            return false
        end)
    end
end
-- ============================================================
-- ГЛАВНАЯ ФУНКЦИЯ
-- ============================================================
local function main()
    create_window()
    Gtk.main()
end

main()
