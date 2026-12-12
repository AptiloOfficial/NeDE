/*
 * NeDE Desktop (nedesktop) — desktop icons + trash, GTK3 + gtk-layer-shell
 *
 * Build (same as before, no new dependencies):
 *   gcc -O2 -Wall -Wextra desktop.c -o nedesktop \
 *       $(pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0)
 *
 * Modes:
 *   default        compact: the layer surface is only as big as the icon grid
 *                  (a few hundred KB of buffer instead of a screen-sized one)
 *   --fullscreen   old layout: screen-sized surface, trash in the bottom-right
 *                  corner, right-click works anywhere on the desktop
 *                  (or set NEDESKTOP_FULLSCREEN=1)
 *
 * Memory notes are marked with [RAM].
 */

#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "../common/nede-common.h"
#if defined(__GLIBC__)
#include <malloc.h>
#endif

/* [Desktop] section of ~/.config/nede/nede.conf (NeDE Settings -> Appearance -> Desktop) */
static NedeDesktopConfig cfg;
#define ICON_SIZE        (cfg.icon_size)
#define TRASH_ICON_SIZE  (cfg.icon_size * 3 / 4)
#define MAX_COLS         (cfg.columns)
#define CELL_W           (cfg.icon_size + 26)
#define CELL_H           (cfg.icon_size + (cfg.show_labels ? 36 : 14))
#define UNUSED           G_GNUC_UNUSED

typedef struct {
    GtkWidget *window, *grid, *trash_btn, *trash_img;
    GtkWidget *desk_menu, *trash_menu, *trash_empty_item;
    char      *desktop_dir, *trash_files;
    gboolean   fullscreen_mode;
    guint      refresh_id, trash_id;
    GFileMonitor *desk_mon, *trash_mon;
} Desktop;

typedef struct {
    char *name, *exec, *icon;
    char *path;          /* plain file/folder: opened with the default application */
    GIcon *gicon;        /* its icon (from the content type) */
} Entry;

static Desktop app;

/* ====================================================================== */
/*  HELPERS                                                               */
/* ====================================================================== */

/* [RAM] return freed heap pages to the OS (glibc only) */
static gboolean trim_cb(gpointer d UNUSED) {
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
    return G_SOURCE_REMOVE;
}

static int ui_scale(void) {
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    if (!m && gdk_display_get_n_monitors(d) > 0) m = gdk_display_get_monitor(d, 0);
    return m ? MAX(1, gdk_monitor_get_scale_factor(m)) : 1;
}

static void launch(const char *cmd) {
    GError *e = NULL;
    /* GLib spawns and reaps the child: no zombies, no fork() of the whole GTK heap */
    if (!g_spawn_command_line_async(cmd, &e)) {
        g_printerr("nedesktop: cannot run '%s': %s\n", cmd, e->message);
        g_error_free(e);
    }
}

/* ====================================================================== */
/*  TRASH                                                                 */
/* ====================================================================== */

/* Top-level objects in the trash (what a file manager shows). No shell, no `find`. */
static int trash_count(void) {
    GDir *d = g_dir_open(app.trash_files, 0, NULL);
    if (!d) return 0;
    int n = 0;
    while (g_dir_read_name(d)) n++;
    g_dir_close(d);
    return n;
}

static void update_trash_icon(void) {
    gtk_image_set_from_icon_name(GTK_IMAGE(app.trash_img),
                                 trash_count() ? "user-trash-full" : "user-trash",
                                 GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(app.trash_img), TRASH_ICON_SIZE);
}

static gboolean trash_update_cb(gpointer d UNUSED) {
    app.trash_id = 0;
    update_trash_icon();
    return G_SOURCE_REMOVE;
}

static void schedule_trash_update(void) {
    if (!app.trash_id) app.trash_id = g_timeout_add(250, trash_update_cb, NULL);
}

static void open_trash(GtkWidget *w UNUSED, gpointer d UNUSED) {
    /* Old code used system() in a loop: it blocked the whole desktop until the
     * file manager was closed. Now: pick the first installed one and detach. */
    static const char *managers[] = { "thunar", "pcmanfm", "nautilus", "caja", "nemo", "dolphin", NULL };
    for (int i = 0; managers[i]; i++) {
        char *path = g_find_program_in_path(managers[i]);
        if (!path) continue;
        char *argv[] = { path, "trash:///", NULL };
        GError *e = NULL;
        if (!g_spawn_async(NULL, argv, NULL, (GSpawnFlags)0, NULL, NULL, NULL, &e)) {
            g_printerr("nedesktop: %s: %s\n", managers[i], e->message);
            g_error_free(e);
            g_free(path);
            continue;
        }
        g_free(path);
        return;
    }
    g_printerr("nedesktop: no supported file manager found\n");
}

static void on_empty_done(GObject *src, GAsyncResult *res, gpointer d UNUSED) {
    g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
    g_object_unref(src);
    schedule_trash_update();
}

static void empty_trash(GtkWidget *w UNUSED, gpointer d UNUSED) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                               "%s", _("Clear trash?"));
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                                             "%s", _("Think twice, you won't be able to recover data."));
    gboolean yes = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(dialog);
    if (!yes) return;

    GError *e = NULL;
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                      &e, "gio", "trash", "--empty", NULL);
    if (p) {
        g_subprocess_wait_async(p, NULL, on_empty_done, NULL);   /* async, no shell */
    } else {
        g_printerr("nedesktop: gio trash --empty: %s\n", e->message);
        g_error_free(e);
    }
}

static gboolean on_trash_press(GtkWidget *w UNUSED, GdkEventButton *ev, gpointer d UNUSED) {
    if (ev->button != 3) return FALSE;

    int n = trash_count();
    char label[128];
    snprintf(label, sizeof label, _("Clear bin? (%d objects)"), n);
    gtk_menu_item_set_label(GTK_MENU_ITEM(app.trash_empty_item), label);
    gtk_widget_set_sensitive(app.trash_empty_item, n > 0);
    gtk_menu_popup_at_pointer(GTK_MENU(app.trash_menu), (GdkEvent *)ev);   /* menu is built once */
    return TRUE;
}

/* ====================================================================== */
/*  DESKTOP ENTRIES                                                       */
/* ====================================================================== */

static void entry_free(gpointer p) {
    Entry *e = p;
    g_free(e->name);
    g_free(e->exec);
    g_free(e->icon);
    g_free(e->path);
    if (e->gicon) g_object_unref(e->gicon);
    g_free(e);
}

/* Drop %-field codes (%U %f %i ...), keep a literal %% */
static char *clean_exec(const char *exec) {
    GString *s = g_string_new(NULL);
    for (const char *p = exec; *p; p++) {
        if (*p == '%' && p[1]) {
            if (p[1] == '%') g_string_append_c(s, '%');
            p++;
        } else {
            g_string_append_c(s, *p);
        }
    }
    return g_strstrip(g_string_free(s, FALSE));
}

static gint entry_cmp(gconstpointer a, gconstpointer b) {
    /* the old code strcmp()'ed the struct pointers themselves, so the order was random */
    const Entry *x = *(Entry *const *)a, *y = *(Entry *const *)b;
    return g_utf8_collate(x->name, y->name);
}

/* [RAM] entries are temporary: they live only while the grid is being rebuilt
 * (the old code kept the whole list, including the unused mtime, until exit). */
static GPtrArray *load_entries(void) {
    GPtrArray *arr = g_ptr_array_new_with_free_func(entry_free);
    if (!cfg.show_icons) return arr;

    GDir *dir = g_dir_open(app.desktop_dir, 0, NULL);
    if (!dir) {
        g_mkdir_with_parents(app.desktop_dir, 0755);
        dir = g_dir_open(app.desktop_dir, 0, NULL);
        if (!dir) return arr;
    }

    const char *fn;
    while ((fn = g_dir_read_name(dir))) {
        if (fn[0] == '.') continue;                       /* hidden files */
        char *path = g_build_filename(app.desktop_dir, fn, NULL);

        if (g_str_has_suffix(fn, ".desktop")) {           /* launcher */
            GKeyFile *kf = g_key_file_new();
            if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
                char *name = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
                char *exec = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
                char *type = g_key_file_get_string(kf, "Desktop Entry", "Type", NULL);
                gboolean hidden = g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL) ||
                                  g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL);

                if (name && exec && !hidden && g_strcmp0(type, "Application") == 0) {
                    Entry *e = g_new0(Entry, 1);
                    e->name = name;  name = NULL;             /* ownership moves to the entry */
                    e->exec = clean_exec(exec);
                    e->icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
                    g_ptr_array_add(arr, e);
                }
                g_free(name);
                g_free(exec);
                g_free(type);
            }
            g_key_file_free(kf);
        } else {                                          /* any other file or folder */
            GFile *f = g_file_new_for_path(path);
            GFileInfo *info = g_file_query_info(f, "standard::display-name,standard::icon",
                                                G_FILE_QUERY_INFO_NONE, NULL, NULL);
            if (info) {
                Entry *e = g_new0(Entry, 1);
                e->name = g_strdup(g_file_info_get_display_name(info));
                e->path = g_strdup(path);
                GIcon *gi = g_file_info_get_icon(info);
                if (gi) e->gicon = g_object_ref(gi);
                g_ptr_array_add(arr, e);
                g_object_unref(info);
            }
            g_object_unref(f);
        }
        g_free(path);
    }
    g_dir_close(dir);

    g_ptr_array_sort(arr, entry_cmp);
    return arr;
}

/* ====================================================================== */
/*  ICONS AND BUTTONS                                                     */
/* ====================================================================== */

/* [RAM] File icons are decoded straight at the size they are shown at
 * (64x64 -> 16 KB). gtk_image_new_from_file() kept the full-size pixbuf and
 * ignored gtk_image_set_pixel_size(), so a 512x512 icon cost 1 MB. */
static GtkWidget *make_icon(const char *icon_name, GIcon *gicon) {
    GtkWidget *img = NULL;

    if (gicon) {                                          /* files and folders */
        img = gtk_image_new_from_gicon(gicon, GTK_ICON_SIZE_DIALOG);
        gtk_image_set_pixel_size(GTK_IMAGE(img), ICON_SIZE);
        return img;
    }

    if (icon_name && g_path_is_absolute(icon_name)) {
        int scale = ui_scale();
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(icon_name, ICON_SIZE * scale,
                                                         ICON_SIZE * scale, NULL);
        if (pb) {
            cairo_surface_t *s = gdk_cairo_surface_create_from_pixbuf(pb, scale, NULL);
            img = gtk_image_new_from_surface(s);
            cairo_surface_destroy(s);
            g_object_unref(pb);
        }
    }
    if (!img) {
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        const char *name = (icon_name && *icon_name && gtk_icon_theme_has_icon(theme, icon_name))
                               ? icon_name : "application-x-executable";
        img = gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_DIALOG);
        gtk_image_set_pixel_size(GTK_IMAGE(img), ICON_SIZE);
    }
    return img;
}

static void on_app_clicked(GtkWidget *btn, gpointer d UNUSED) {
    const char *exec = g_object_get_data(G_OBJECT(btn), "exec");
    const char *path = g_object_get_data(G_OBJECT(btn), "path");
    if (exec) {
        launch(exec);
    } else if (path) {
        char *uri = g_filename_to_uri(path, NULL, NULL);
        GError *e = NULL;
        if (uri && !g_app_info_launch_default_for_uri(uri, NULL, &e)) {
            g_printerr("nedesktop: cannot open '%s': %s\n", path, e->message);
            g_error_free(e);
        }
        g_free(uri);
    }
}

static GtkWidget *make_app_button(const Entry *e) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_size_request(btn, CELL_W, CELL_H);
    gtk_widget_set_tooltip_text(btn, e->name);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(btn), vbox);

    GtkWidget *icon = make_icon(e->icon, e->gicon);
    gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(vbox), icon, FALSE, FALSE, 0);

    /* the old code cut the name by bytes and could split a UTF-8 character */
    GtkWidget *label = gtk_label_new(e->name);
    gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 12);
    gtk_label_set_lines(GTK_LABEL(label), 2);
    gtk_box_pack_start(GTK_BOX(vbox), label, FALSE, FALSE, 0);
    if (!cfg.show_labels) gtk_widget_set_no_show_all(label, TRUE);

    /* owned by the button: freed when it is destroyed (the old g_strdup() leaked on every refresh) */
    if (e->exec) g_object_set_data_full(G_OBJECT(btn), "exec", g_strdup(e->exec), g_free);
    if (e->path) g_object_set_data_full(G_OBJECT(btn), "path", g_strdup(e->path), g_free);
    g_signal_connect(btn, "clicked", G_CALLBACK(on_app_clicked), NULL);
    return btn;
}

/* ====================================================================== */
/*  GRID                                                                  */
/* ====================================================================== */

static void rebuild_grid(void) {
    /* the trash button is permanent: in compact mode it lives in the grid, so detach it first */
    gboolean had_trash = FALSE;
    GList *children = gtk_container_get_children(GTK_CONTAINER(app.grid));
    for (GList *l = children; l; l = l->next) {
        GtkWidget *w = l->data;
        if (w == app.trash_btn) {
            g_object_ref(w);
            gtk_container_remove(GTK_CONTAINER(app.grid), w);
            had_trash = TRUE;
        } else {
            gtk_widget_destroy(w);
        }
    }
    g_list_free(children);

    GPtrArray *entries = load_entries();
    int row = 0, col = 0;
    for (guint i = 0; i < entries->len; i++) {
        GtkWidget *btn = make_app_button(g_ptr_array_index(entries, i));
        gtk_widget_set_halign(btn, GTK_ALIGN_START);
        gtk_widget_set_valign(btn, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(app.grid), btn, col, row, 1, 1);
        gtk_widget_show_all(btn);
        if (++col >= MAX_COLS) { col = 0; row++; }
    }
    g_ptr_array_free(entries, TRUE);

    if (!app.fullscreen_mode && cfg.show_trash) {  /* compact: trash is the last cell */
        gtk_grid_attach(GTK_GRID(app.grid), app.trash_btn, col, row, 1, 1);
        gtk_widget_show_all(app.trash_btn);
        if (had_trash) g_object_unref(app.trash_btn);
        gtk_window_resize(GTK_WINDOW(app.window), 1, 1);   /* shrink the surface to the content */
    }
    g_idle_add(trim_cb, NULL);
}

static gboolean refresh_cb(gpointer d UNUSED) {
    app.refresh_id = 0;
    rebuild_grid();
    return G_SOURCE_REMOVE;
}

/* several file events in a row (a download, a copy) -> one rebuild */
static void schedule_refresh(void) {
    if (!app.refresh_id) app.refresh_id = g_timeout_add(300, refresh_cb, NULL);
}

/* ====================================================================== */
/*  FILE MONITORS (inotify, in-process; replaces manual F5)               */
/* ====================================================================== */

static void on_desktop_changed(GFileMonitor *m UNUSED, GFile *f UNUSED, GFile *other UNUSED,
                               GFileMonitorEvent ev UNUSED, gpointer d UNUSED) {
    schedule_refresh();                       /* launchers, files and folders alike */
}

static void on_trash_changed(GFileMonitor *m UNUSED, GFile *f UNUSED, GFile *other UNUSED,
                             GFileMonitorEvent ev UNUSED, gpointer d UNUSED) {
    schedule_trash_update();
}

static GFileMonitor *watch_dir(const char *path, GCallback cb) {
    GFile *f = g_file_new_for_path(path);
    GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    g_object_unref(f);
    if (m) g_signal_connect(m, "changed", cb, NULL);
    return m;
}

/* ====================================================================== */
/*  MENUS (built once, reused)                                            */
/* ====================================================================== */

static void on_create_folder(GtkWidget *w UNUSED, gpointer d UNUSED) {
    GDateTime *now = g_date_time_new_now_local();
    char *stamp = g_date_time_format(now, "%Y-%m-%d_%H-%M-%S");
    g_date_time_unref(now);

    char *name = g_strdup_printf("Folder_%s", stamp);
    g_free(stamp);
    char *path = g_build_filename(app.desktop_dir, name, NULL);
    g_mkdir(path, 0755);
    g_free(path);
    g_free(name);
    schedule_refresh();
}

static void on_refresh_clicked(GtkWidget *w UNUSED, gpointer d UNUSED) {
    rebuild_grid();
    update_trash_icon();
}

static gboolean on_desktop_press(GtkWidget *w UNUSED, GdkEventButton *ev, gpointer d UNUSED) {
    if (ev->button != 3) return FALSE;
    gtk_menu_popup_at_pointer(GTK_MENU(app.desk_menu), (GdkEvent *)ev);
    return TRUE;
}

static void build_menus(void) {
    app.desk_menu = gtk_menu_new();
    GtkWidget *folder = gtk_menu_item_new_with_label(_("Create folder"));
    GtkWidget *refresh = gtk_menu_item_new_with_label(_("Refresh"));
    g_signal_connect(folder, "activate", G_CALLBACK(on_create_folder), NULL);
    g_signal_connect(refresh, "activate", G_CALLBACK(on_refresh_clicked), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.desk_menu), folder);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.desk_menu), refresh);
    gtk_widget_show_all(app.desk_menu);

    app.trash_menu = gtk_menu_new();
    app.trash_empty_item = gtk_menu_item_new_with_label(_("Clear bin?"));
    GtkWidget *open = gtk_menu_item_new_with_label(_("Open Bin"));
    g_signal_connect(app.trash_empty_item, "activate", G_CALLBACK(empty_trash), NULL);
    g_signal_connect(open, "activate", G_CALLBACK(open_trash), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.trash_menu), app.trash_empty_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(app.trash_menu), open);
    gtk_widget_show_all(app.trash_menu);
}

/* ====================================================================== */
/*  TRASH BUTTON                                                          */
/* ====================================================================== */

/* [RAM] a theme icon instead of the "🗑" emoji: the emoji pulls the colour
 * emoji font (several MB) into the process for a single glyph. */
static GtkWidget *create_trash_button(void) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_size_request(btn, CELL_W - 10, CELL_H - 10);
    gtk_widget_set_tooltip_text(btn, _("Bin"));

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_container_add(GTK_CONTAINER(btn), vbox);

    app.trash_img = gtk_image_new();
    gtk_widget_set_halign(app.trash_img, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(vbox), app.trash_img, FALSE, FALSE, 0);

    GtkWidget *label = gtk_label_new(_("Bin"));
    gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(vbox), label, FALSE, FALSE, 0);
    if (!cfg.show_labels) gtk_widget_set_no_show_all(label, TRUE);

    g_signal_connect(btn, "clicked", G_CALLBACK(open_trash), NULL);
    g_signal_connect(btn, "button-press-event", G_CALLBACK(on_trash_press), NULL);
    return btn;
}

/* ====================================================================== */
/*  CSS                                                                   */
/* ====================================================================== */

static const char *CSS_FMT =
    "window { background-color: transparent; }"
    "button {"
    "   background-color: rgba(255, 255, 255, 0.0);"
    "   color: %1$s;"
    "   border: none;"
    "   border-radius: 10px;"
    "   padding: 8px;"
    "   transition: all 0.15s ease;"
    "}"
    "button:hover {"
    "   background-color: rgba(255, 255, 255, 0.08);"
    "   box-shadow: 0 2px 8px rgba(0,0,0,0.3);"
    "}"
    "button:active { background-color: rgba(255, 255, 255, 0.05); }"
    "label {"
    "   color: %1$s;"
    "   font-size: 11px;"
    "   text-shadow: 0 1px 4px rgba(0,0,0,0.9);"
    "   font-weight: 400;"
    "}";

static void apply_css(void) {
    GtkCssProvider *provider = gtk_css_provider_new();
    char *css = g_strdup_printf(CSS_FMT, cfg.label_color);   /* validated "#rrggbb" */
    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    g_free(css);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

/* ====================================================================== */
/*  MAIN                                                                  */
/* ====================================================================== */

int main(int argc, char **argv) {
    /* [RAM] glibc allocator: one arena instead of one per thread, big blocks
     * go back to the OS immediately, the heap top is trimmed more eagerly. */
#if defined(__GLIBC__)
    mallopt(M_ARENA_MAX, 1);
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    mallopt(M_TRIM_THRESHOLD, 256 * 1024);
#endif
    /* [RAM] no accessibility bridge (AT-SPI + a D-Bus connection) and no GL/EGL
     * stack: this program draws a few buttons. Both can be overridden from the
     * environment (FALSE = don't overwrite). */
    g_setenv("NO_AT_BRIDGE", "1", FALSE);
    g_setenv("GDK_GL", "disable", FALSE);

    nede_i18n_init();           /* language from ~/.config/nede/nede.conf */
    gtk_disable_setlocale();    /* nede_i18n_init() already called setlocale() */
    gtk_init(&argc, &argv);

    GKeyFile *kf = nede_config_load();
    nede_desktop_config_load(kf, &cfg);
    g_key_file_free(kf);

    const char *fs = g_getenv("NEDESKTOP_FULLSCREEN");
    app.fullscreen_mode = fs && *fs && strcmp(fs, "0") != 0;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--fullscreen")) app.fullscreen_mode = TRUE;

    /* XDG user dir (~/.config/user-dirs.dirs): "~/Рабочий стол" on a Russian system */
    const char *xdg = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    app.desktop_dir = (xdg && *xdg && strcmp(xdg, g_get_home_dir()) != 0)
                          ? g_strdup(xdg) : g_build_filename(g_get_home_dir(), "Desktop", NULL);
    char *trash_root = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
    app.trash_files = g_build_filename(trash_root, "files", NULL);

    /* ---- window (layer-shell, BOTTOM layer) ---- */
    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win = GTK_WINDOW(app.window);
    gtk_window_set_title(win, "NeDE Desktop");
    gtk_window_set_decorated(win, FALSE);

    gtk_layer_init_for_window(win);
    gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    if (app.fullscreen_mode) {            /* [RAM] compact mode leaves RIGHT/BOTTOM free: small surface */
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    }
    gtk_layer_set_exclusive_zone(win, -1);
    gtk_layer_set_namespace(win, "desktop");

    /* ---- widgets ---- */
    GtkWidget *event_box = gtk_event_box_new();
    gtk_widget_add_events(event_box, GDK_BUTTON_PRESS_MASK);
    gtk_container_add(GTK_CONTAINER(app.window), event_box);

    app.grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(app.grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(app.grid), 12);
    gtk_widget_set_margin_top(app.grid, 30);
    gtk_widget_set_margin_start(app.grid, 30);
    gtk_widget_set_margin_bottom(app.grid, 30);
    gtk_widget_set_margin_end(app.grid, 30);

    app.trash_btn = create_trash_button();

    if (app.fullscreen_mode) {            /* old look: trash pinned to the bottom-right corner */
        GtkWidget *overlay = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(event_box), overlay);
        gtk_container_add(GTK_CONTAINER(overlay), app.grid);
        gtk_widget_set_halign(app.grid, GTK_ALIGN_START);
        gtk_widget_set_valign(app.grid, GTK_ALIGN_START);
        gtk_widget_set_halign(app.trash_btn, GTK_ALIGN_END);
        gtk_widget_set_valign(app.trash_btn, GTK_ALIGN_END);
        gtk_widget_set_margin_end(app.trash_btn, 30);
        gtk_widget_set_margin_bottom(app.trash_btn, 30);
        if (cfg.show_trash) gtk_overlay_add_overlay(GTK_OVERLAY(overlay), app.trash_btn);
    } else {
        gtk_container_add(GTK_CONTAINER(event_box), app.grid);
    }

    apply_css();
    build_menus();
    g_signal_connect(event_box, "button-press-event", G_CALLBACK(on_desktop_press), NULL);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    rebuild_grid();
    update_trash_icon();

    app.desk_mon = watch_dir(app.desktop_dir, G_CALLBACK(on_desktop_changed));
    app.trash_mon = watch_dir(app.trash_files, G_CALLBACK(on_trash_changed));  /* not recursive: watch files/ itself */
    g_free(trash_root);

    gtk_widget_show_all(app.window);
    g_idle_add(trim_cb, NULL);
    gtk_main();

    if (app.desk_mon) g_object_unref(app.desk_mon);
    if (app.trash_mon) g_object_unref(app.trash_mon);
    g_free(app.desktop_dir);
    g_free(app.trash_files);
    nede_desktop_config_clear(&cfg);
    return 0;
}
