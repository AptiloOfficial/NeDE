/*
 * nedeterminal — NeDE Terminal, GTK3 + VTE.
 *
 * Build:
 *   gcc -O2 -Wall -Wextra terminal.c -o nedeterminal \
 *       $(pkg-config --cflags --libs gtk+-3.0 vte-2.91)
 *
 * Usage:
 *   nedeterminal [-w DIR] [-T TITLE] [-e COMMAND [ARGS...]]
 *     -e / -x      run COMMAND instead of the shell (everything after it is its argv);
 *                  the window closes when the command exits
 *     -w, --working-directory=DIR
 *     -T, --title=TITLE
 *
 * Settings live in the [Terminal] section of ~/.config/nede/nede.conf and are
 * edited in NeDE Settings -> Appearance -> Terminal. They are re-read while
 * the terminal runs, so changes show up in open windows at once.
 *
 * Keys:
 *   Ctrl+Shift+C / V        copy / paste          Ctrl+Shift+T   new tab
 *   Ctrl+Shift+N            new window            Ctrl+Shift+W   close tab
 *   Ctrl+PgUp / PgDn        previous / next tab   Alt+1..9       go to tab
 *   Ctrl+Shift+PgUp / PgDn  move tab              F11            full screen
 *   Ctrl + / - / 0          zoom in / out / reset Ctrl+click     open a link
 */

#include <gtk/gtk.h>
#include <vte/vte.h>
#include <string.h>
#include <stdlib.h>

#include "../common/nede-term.h"

#define UNUSED G_GNUC_UNUSED
#ifndef PCRE2_MULTILINE
#define PCRE2_MULTILINE 0x00000400u          /* VTE wants this flag on match regexes */
#endif

/* ---------------------------------------------------------------- */

typedef struct {
    GtkWidget *win, *nb;
    GFileMonitor *mon;
    guint reload_id;
    NedeTermConfig cfg;
    double zoom;
    char **cmd;                      /* -e command (NULL: login shell)    */
    char *first_dir, *title;
} Term;

static Term T;

static const char *URL_REGEX =
    "(?:https?|ftp)://[-[:alnum:]\\Q,?;.:/!%$^*&~\"#'\\E]+[-[:alnum:]\\Q/%$^*&~#\\E]";

/* ---------------------------------------------------------------- */
/*  config -> terminal                                               */
/* ---------------------------------------------------------------- */

static VteTerminal *page_term(GtkWidget *page) {
    return page ? VTE_TERMINAL(gtk_bin_get_child(GTK_BIN(page))) : NULL;
}

static VteTerminal *current_term(void) {
    int n = gtk_notebook_get_current_page(GTK_NOTEBOOK(T.nb));
    return n < 0 ? NULL : page_term(gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), n));
}

static void apply_config(VteTerminal *t) {
    const NedeTermScheme *sc = nede_term_scheme(T.cfg.scheme);
    GdkRGBA fg, bg, cur, pal[16];
    gdk_rgba_parse(&fg, sc->fg);
    gdk_rgba_parse(&bg, sc->bg);
    gdk_rgba_parse(&cur, sc->cursor);
    for (int i = 0; i < 16; i++) gdk_rgba_parse(&pal[i], sc->palette[i]);
    bg.alpha = T.cfg.opacity / 100.0;

    vte_terminal_set_colors(t, &fg, &bg, pal, 16);
    vte_terminal_set_color_cursor(t, &cur);

    PangoFontDescription *fd = pango_font_description_from_string(T.cfg.font);
    vte_terminal_set_font(t, fd);
    pango_font_description_free(fd);
    vte_terminal_set_font_scale(t, T.zoom);

    vte_terminal_set_scrollback_lines(t, T.cfg.scrollback);
    vte_terminal_set_cursor_shape(t,
        !g_strcmp0(T.cfg.cursor_shape, "ibeam")     ? VTE_CURSOR_SHAPE_IBEAM :
        !g_strcmp0(T.cfg.cursor_shape, "underline") ? VTE_CURSOR_SHAPE_UNDERLINE
                                                    : VTE_CURSOR_SHAPE_BLOCK);
    vte_terminal_set_cursor_blink_mode(t, T.cfg.cursor_blink ? VTE_CURSOR_BLINK_ON
                                                             : VTE_CURSOR_BLINK_OFF);
}

static void apply_config_all(void) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb));
    for (int i = 0; i < n; i++)
        apply_config(page_term(gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), i)));
}

static gboolean reload_cb(gpointer d UNUSED) {
    T.reload_id = 0;
    GKeyFile *kf = nede_config_load();
    nede_term_config_clear(&T.cfg);
    nede_term_config_load(kf, &T.cfg);
    g_key_file_free(kf);
    apply_config_all();
    return G_SOURCE_REMOVE;
}

static void on_conf_changed(GFileMonitor *m UNUSED, GFile *f UNUSED, GFile *o UNUSED,
                            GFileMonitorEvent ev UNUSED, gpointer d UNUSED) {
    if (!T.reload_id) T.reload_id = g_timeout_add(250, reload_cb, NULL);   /* one reload per burst */
}

/* ---------------------------------------------------------------- */
/*  tabs                                                             */
/* ---------------------------------------------------------------- */

static void update_tabs_visible(void) {
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(T.nb), gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb)) > 1);
}

static void close_page(GtkWidget *page) {
    gtk_notebook_remove_page(GTK_NOTEBOOK(T.nb), gtk_notebook_page_num(GTK_NOTEBOOK(T.nb), page));
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb)) == 0) gtk_widget_destroy(T.win);
    else update_tabs_visible();
}

static void on_child_exited(VteTerminal *t, int status UNUSED, gpointer page) {
    (void)t;
    close_page(GTK_WIDGET(page));
}

static void sync_title(VteTerminal *t) {
    const char *title = vte_terminal_get_window_title(t);
    GtkWidget *page = gtk_widget_get_parent(GTK_WIDGET(t));
    GtkWidget *lbl = g_object_get_data(G_OBJECT(page), "tab-label");
    const char *shown = (title && *title) ? title : _("Terminal");
    if (lbl) {
        gtk_label_set_text(GTK_LABEL(lbl), shown);
        gtk_widget_set_tooltip_text(lbl, shown);
    }
    if (t == current_term())
        gtk_window_set_title(GTK_WINDOW(T.win), T.title ? T.title : shown);
}

static void on_title_changed(VteTerminal *t, gpointer d UNUSED) { sync_title(t); }

static void on_switch_page(GtkNotebook *nb UNUSED, GtkWidget *page, guint n UNUSED, gpointer d UNUSED) {
    sync_title(page_term(page));
}

static void on_tab_close_clicked(GtkWidget *b UNUSED, gpointer page) { close_page(GTK_WIDGET(page)); }

static void on_spawned(VteTerminal *t, GPid pid, GError *err, gpointer page) {
    if (err) {
        g_printerr("nedeterminal: %s\n", err->message);
        close_page(GTK_WIDGET(page));
        return;
    }
    g_object_set_data(G_OBJECT(gtk_widget_get_parent(GTK_WIDGET(t))), "pid", GINT_TO_POINTER(pid));
}

static char *shell_path(void) {
    if (T.cfg.shell && *T.cfg.shell) {
        char *p = g_find_program_in_path(T.cfg.shell);
        if (p) return p;
    }
    const char *sh = g_getenv("SHELL");
    if (sh && *sh && g_file_test(sh, G_FILE_TEST_IS_EXECUTABLE)) return g_strdup(sh);
    return g_strdup("/bin/sh");
}

/* cwd of the shell running in the page (for "new tab here") */
static char *page_cwd(GtkWidget *page) {
    if (!page) return NULL;
    int pid = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(page), "pid"));
    if (pid <= 0) return NULL;
    char *link = g_strdup_printf("/proc/%d/cwd", pid);
    char *dir = g_file_read_link(link, NULL);
    g_free(link);
    return dir;
}

static char *current_cwd(void) {
    int n = gtk_notebook_get_current_page(GTK_NOTEBOOK(T.nb));
    return n < 0 ? NULL : page_cwd(gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), n));
}

static gboolean on_term_button(GtkWidget *w, GdkEventButton *ev, gpointer d UNUSED);

static void new_tab(const char *dir, gboolean use_cmd) {
    GtkWidget *term = vte_terminal_new();
    GtkWidget *page = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(page), term);

    VteTerminal *t = VTE_TERMINAL(term);
    vte_terminal_set_scroll_on_keystroke(t, TRUE);
    vte_terminal_set_scroll_on_output(t, FALSE);
    vte_terminal_set_mouse_autohide(t, TRUE);
    vte_terminal_set_audible_bell(t, FALSE);
    vte_terminal_set_allow_hyperlink(t, TRUE);
    apply_config(t);

    GError *re_err = NULL;
    VteRegex *re = vte_regex_new_for_match(URL_REGEX, -1, PCRE2_MULTILINE, &re_err);
    if (re) {
        int tag = vte_terminal_match_add_regex(t, re, 0);
        vte_terminal_match_set_cursor_name(t, tag, "pointer");
        vte_regex_unref(re);
    }
    g_clear_error(&re_err);

    /* tab label: title + close button */
    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *lbl = gtk_label_new(_("Terminal"));
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 22);
    gtk_widget_set_hexpand(lbl, TRUE);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(x), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(x, FALSE);
    g_signal_connect(x, "clicked", G_CALLBACK(on_tab_close_clicked), page);
    gtk_box_pack_start(GTK_BOX(hb), lbl, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), x, FALSE, FALSE, 0);
    gtk_widget_show_all(hb);
    g_object_set_data(G_OBJECT(page), "tab-label", lbl);

    g_signal_connect(term, "child-exited", G_CALLBACK(on_child_exited), page);
    g_signal_connect(term, "window-title-changed", G_CALLBACK(on_title_changed), NULL);
    g_signal_connect(term, "button-press-event", G_CALLBACK(on_term_button), NULL);

    int n = gtk_notebook_append_page(GTK_NOTEBOOK(T.nb), page, hb);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(T.nb), page, TRUE);
    gtk_widget_show_all(page);
    update_tabs_visible();
    gtk_notebook_set_current_page(GTK_NOTEBOOK(T.nb), n);
    gtk_widget_grab_focus(term);

    /* what to run */
    char **argv;
    GSpawnFlags fl = G_SPAWN_SEARCH_PATH;
    if (use_cmd && T.cmd) {
        argv = g_strdupv(T.cmd);
    } else {
        argv = g_new0(char *, 2);
        argv[0] = shell_path();
    }
    char **env = g_get_environ();
    env = g_environ_setenv(env, "TERM", "xterm-256color", TRUE);
    env = g_environ_setenv(env, "COLORTERM", "truecolor", TRUE);
    env = g_environ_unsetenv(env, "NEDE_LOCALEDIR");

    vte_terminal_spawn_async(t, VTE_PTY_DEFAULT, dir, argv, env, fl,
                             NULL, NULL, NULL, -1, NULL, on_spawned, page);
    g_strfreev(argv);
    g_strfreev(env);
}

static void new_tab_here(void) {
    char *dir = current_cwd();
    new_tab(dir, FALSE);
    g_free(dir);
}

static void new_window(void) {
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    char *dir = current_cwd();
    char *argv[] = { exe ? exe : (char *)"nedeterminal", NULL };
    g_spawn_async(dir, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    g_free(exe);
    g_free(dir);
}

/* ---------------------------------------------------------------- */
/*  clipboard, zoom, menu                                            */
/* ---------------------------------------------------------------- */

static void do_copy(void) {
    VteTerminal *t = current_term();
    if (t && vte_terminal_get_has_selection(t)) vte_terminal_copy_clipboard_format(t, VTE_FORMAT_TEXT);
}

static void do_paste(void) {
    VteTerminal *t = current_term();
    if (t) vte_terminal_paste_clipboard(t);
}

static void set_zoom(double z) {
    T.zoom = CLAMP(z, 0.4, 4.0);
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb));
    for (int i = 0; i < n; i++)
        vte_terminal_set_font_scale(page_term(gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), i)), T.zoom);
}

static void m_copy(GtkWidget *w UNUSED, gpointer d UNUSED)  { do_copy(); }
static void m_paste(GtkWidget *w UNUSED, gpointer d UNUSED) { do_paste(); }
static void m_tab(GtkWidget *w UNUSED, gpointer d UNUSED)   { new_tab_here(); }
static void m_win(GtkWidget *w UNUSED, gpointer d UNUSED)   { new_window(); }
static void m_close(GtkWidget *w UNUSED, gpointer d UNUSED) {
    int n = gtk_notebook_get_current_page(GTK_NOTEBOOK(T.nb));
    if (n >= 0) close_page(gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), n));
}
static void m_settings(GtkWidget *w UNUSED, gpointer d UNUSED) {
    char *argv[] = { (char *)"nedesettings", (char *)"--page=appearance", (char *)"--tab=terminal", NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}

static GtkWidget *menu_item(GtkWidget *menu, const char *label, GCallback cb, gboolean sensitive) {
    GtkWidget *mi = gtk_menu_item_new_with_label(label);
    gtk_widget_set_sensitive(mi, sensitive);
    if (cb) g_signal_connect(mi, "activate", cb, NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    return mi;
}

static gboolean on_term_button(GtkWidget *w, GdkEventButton *ev, gpointer d UNUSED) {
    VteTerminal *t = VTE_TERMINAL(w);

    if (ev->button == 1 && (ev->state & GDK_CONTROL_MASK)) {        /* Ctrl+click: open link */
        int tag = -1;
        char *m = vte_terminal_match_check_event(t, (GdkEvent *)ev, &tag);
        if (m) {
            GError *e = NULL;
            if (!gtk_show_uri_on_window(GTK_WINDOW(T.win), m, ev->time, &e)) {
                g_printerr("nedeterminal: %s\n", e->message);
                g_error_free(e);
            }
            g_free(m);
            return TRUE;
        }
    }
    if (ev->button == 3) {
        GtkWidget *menu = gtk_menu_new();
        menu_item(menu, _("Copy"), G_CALLBACK(m_copy), vte_terminal_get_has_selection(t));
        menu_item(menu, _("Paste"), G_CALLBACK(m_paste), TRUE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        menu_item(menu, _("New tab"), G_CALLBACK(m_tab), TRUE);
        menu_item(menu, _("New window"), G_CALLBACK(m_win), TRUE);
        menu_item(menu, _("Close tab"), G_CALLBACK(m_close), TRUE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        menu_item(menu, _("Terminal settings…"), G_CALLBACK(m_settings), TRUE);
        gtk_widget_show_all(menu);
        g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
        gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
        return TRUE;
    }
    return FALSE;
}

/* ---------------------------------------------------------------- */
/*  window                                                           */
/* ---------------------------------------------------------------- */

static void go_page(int delta) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb));
    if (n < 2) return;
    int cur = gtk_notebook_get_current_page(GTK_NOTEBOOK(T.nb));
    gtk_notebook_set_current_page(GTK_NOTEBOOK(T.nb), (cur + delta + n) % n);
}

static void move_page(int delta) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb));
    int cur = gtk_notebook_get_current_page(GTK_NOTEBOOK(T.nb));
    int to = cur + delta;
    if (n < 2 || to < 0 || to >= n) return;
    gtk_notebook_reorder_child(GTK_NOTEBOOK(T.nb), gtk_notebook_get_nth_page(GTK_NOTEBOOK(T.nb), cur), to);
}

static gboolean on_key(GtkWidget *w UNUSED, GdkEventKey *ev, gpointer d UNUSED) {
    guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
    guint key = gdk_keyval_to_upper(ev->keyval);
    const guint CS = GDK_CONTROL_MASK | GDK_SHIFT_MASK;

    if (mods == CS) {
        switch (key) {
        case GDK_KEY_C: do_copy();      return TRUE;
        case GDK_KEY_V: do_paste();     return TRUE;
        case GDK_KEY_T: new_tab_here(); return TRUE;
        case GDK_KEY_N: new_window();   return TRUE;
        case GDK_KEY_W: m_close(NULL, NULL); return TRUE;
        case GDK_KEY_Page_Up:   move_page(-1); return TRUE;
        case GDK_KEY_Page_Down: move_page(1);  return TRUE;
        default: break;
        }
    }
    if (mods == GDK_CONTROL_MASK || mods == CS) {
        switch (ev->keyval) {
        case GDK_KEY_plus: case GDK_KEY_equal: case GDK_KEY_KP_Add:
            set_zoom(T.zoom + 0.1); return TRUE;
        case GDK_KEY_minus: case GDK_KEY_underscore: case GDK_KEY_KP_Subtract:
            set_zoom(T.zoom - 0.1); return TRUE;
        case GDK_KEY_0: case GDK_KEY_KP_0:
            if (mods == GDK_CONTROL_MASK) { set_zoom(1.0); return TRUE; }
            break;
        default: break;
        }
    }
    if (mods == GDK_CONTROL_MASK) {
        if (ev->keyval == GDK_KEY_Page_Up)   { go_page(-1); return TRUE; }
        if (ev->keyval == GDK_KEY_Page_Down) { go_page(1);  return TRUE; }
    }
    if (mods == GDK_MOD1_MASK && ev->keyval >= GDK_KEY_1 && ev->keyval <= GDK_KEY_9) {
        int n = (int)(ev->keyval - GDK_KEY_1);
        if (n < gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb))) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(T.nb), n);
            return TRUE;
        }
    }
    if (mods == 0 && ev->keyval == GDK_KEY_F11) {
        GdkWindow *gw = gtk_widget_get_window(T.win);
        if (gw && (gdk_window_get_state(gw) & GDK_WINDOW_STATE_FULLSCREEN)) gtk_window_unfullscreen(GTK_WINDOW(T.win));
        else gtk_window_fullscreen(GTK_WINDOW(T.win));
        return TRUE;
    }
    return FALSE;
}

static gboolean on_delete(GtkWidget *w, GdkEvent *ev UNUSED, gpointer d UNUSED) {
    int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(T.nb));
    if (n < 2 || !T.cfg.confirm_close) return FALSE;
    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(w), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                            GTK_BUTTONS_NONE, _("Close this window?"));
    char *m = g_strdup_printf(_("%d tabs are open in this window."), n);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", m);
    g_free(m);
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Close"), GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
    gboolean close = gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dlg);
    return !close;                       /* TRUE keeps the window */
}

static void usage(void) {
    g_print("nedeterminal %s\n"
            "Usage: nedeterminal [-w DIR] [-T TITLE] [-e COMMAND [ARGS...]]\n", NEDE_VERSION);
}

int main(int argc, char **argv) {
    g_setenv("NO_AT_BRIDGE", "1", FALSE);
    nede_i18n_init();
    gtk_disable_setlocale();

    /* our own argument parsing: everything after -e belongs to the command */
    GPtrArray *cmd = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-e") || !strcmp(a, "-x") || !strcmp(a, "--")) {
            if (i + 1 < argc) {
                cmd = g_ptr_array_new();
                for (int j = i + 1; j < argc; j++) g_ptr_array_add(cmd, g_strdup(argv[j]));
                g_ptr_array_add(cmd, NULL);
            }
            break;
        } else if (!strcmp(a, "-w") && i + 1 < argc) {
            T.first_dir = g_strdup(argv[++i]);
        } else if (g_str_has_prefix(a, "--working-directory=")) {
            T.first_dir = g_strdup(a + 20);
        } else if (!strcmp(a, "-T") && i + 1 < argc) {
            T.title = g_strdup(argv[++i]);
        } else if (g_str_has_prefix(a, "--title=")) {
            T.title = g_strdup(a + 8);
        } else if (!strcmp(a, "--version") || !strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage();
            return 0;
        }
    }
    if (cmd) T.cmd = (char **)g_ptr_array_free(cmd, FALSE);

    gtk_init(&argc, &argv);

    GKeyFile *kf = nede_config_load();
    nede_term_config_load(kf, &T.cfg);
    g_key_file_free(kf);
    T.zoom = 1.0;

    T.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(T.win), T.title ? T.title : _("Terminal"));
    gtk_window_set_icon_name(GTK_WINDOW(T.win), "utilities-terminal");
    gtk_window_set_default_size(GTK_WINDOW(T.win), 820, 500);
    gtk_widget_set_name(T.win, "nedeterminal");

    /* a translucent background needs an RGBA visual and a transparent window */
    GdkScreen *scr = gtk_widget_get_screen(T.win);
    GdkVisual *vis = gdk_screen_get_rgba_visual(scr);
    if (vis && gdk_screen_is_composited(scr)) gtk_widget_set_visual(T.win, vis);
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "#nedeterminal { background-color: transparent; }"
        "#nedeterminal notebook > header { background-color: @theme_bg_color; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(scr, GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    T.nb = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(T.nb), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(T.nb), FALSE);
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(T.nb), FALSE);
    gtk_container_add(GTK_CONTAINER(T.win), T.nb);

    g_signal_connect(T.nb, "switch-page", G_CALLBACK(on_switch_page), NULL);
    g_signal_connect(T.win, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(T.win, "delete-event", G_CALLBACK(on_delete), NULL);
    g_signal_connect(T.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    char *conf = nede_config_file();
    GFile *cf = g_file_new_for_path(conf);
    T.mon = g_file_monitor_file(cf, G_FILE_MONITOR_NONE, NULL, NULL);
    if (T.mon) g_signal_connect(T.mon, "changed", G_CALLBACK(on_conf_changed), NULL);
    g_object_unref(cf);
    g_free(conf);

    new_tab(T.first_dir, TRUE);
    gtk_widget_show_all(T.win);
    gtk_main();

    if (T.mon) g_object_unref(T.mon);
    nede_term_config_clear(&T.cfg);
    g_strfreev(T.cmd);
    g_free(T.first_dir);
    g_free(T.title);
    return 0;
}
