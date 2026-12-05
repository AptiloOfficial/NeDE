/*
 * nedesettings — NeDE Settings.
 *
 * Pages: Appearance, Keyboard, Sound (+Bluetooth audio/A2DP), Wi-Fi, Bluetooth, OSD, Language,
 * Updates, About.
 *
 * What is written where:
 *   ~/.config/nede/nede.conf                 [General] language, [OSD] ...
 *   ~/.config/<compositor>/themerc-override  window colours, Alt+Tab (osd.*)
 *   ~/.config/<compositor>/environment       XKB_DEFAULT_LAYOUT / _OPTIONS
 * where <compositor> is necompositor if ~/.config/necompositor exists,
 * otherwise labwc. Only the keys managed here are touched; everything else
 * the user wrote in those files is preserved.
 *
 * Usage: nedesettings [--page=appearance|keyboard|osd|language|updates|sound|wifi|bluetooth|about]
 */

#include <gtk/gtk.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "../common/nede-common.h"
#include "../common/nede-update.h"

/* ---------------------------------------------------------------- */
/*  data tables                                                      */
/* ---------------------------------------------------------------- */

typedef struct {
    const char *key;     /* themerc key                         */
    const char *def;     /* labwc default, used when not set    */
    const char *label;   /* N_() — translated when building UI  */
    GtkWidget  *btn;
} ColorOpt;

static ColorOpt theme_colors[] = {
    { "window.active.title.bg.color",   "#e1dedb", N_("Active title bar"),       NULL },
    { "window.inactive.title.bg.color", "#f6f5f4", N_("Inactive title bar"),     NULL },
    { "window.active.label.text.color",   "#000000", N_("Active title text"),    NULL },
    { "window.inactive.label.text.color", "#000000", N_("Inactive title text"),  NULL },
    { "window.active.border.color",     "#aaaaaa", N_("Active window border"),   NULL },
    { "window.inactive.border.color",   "#aaaaaa", N_("Inactive window border"), NULL },
};

static ColorOpt switcher_colors[] = {
    { "osd.bg.color",         "#e1dedb", N_("Background"), NULL },
    { "osd.border.color",     "#000000", N_("Border"),     NULL },
    { "osd.label.text.color", "#000000", N_("Text"),       NULL },
};

#define N_ELEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const struct { const char *id; const char *label; } XKB_TOGGLES[] = {
    { "none",                  N_("No switching shortcut") },
    { "grp:alt_shift_toggle",  N_("Alt + Shift")           },
    { "grp:ctrl_shift_toggle", N_("Ctrl + Shift")          },
    { "grp:win_space_toggle",  N_("Super + Space")         },
    { "grp:alt_space_toggle",  N_("Alt + Space")           },
    { "grp:caps_toggle",       N_("Caps Lock")             },
};

static const char *SIZE_LABELS[] = { N_("Small"), N_("Medium"), N_("Large") };

typedef struct {
    GtkWidget *win, *stack, *status, *action_bar;
    GtkWidget *border_spin;
    GtkWidget *layout_entry, *toggle_combo;
    GtkWidget *osd_enabled, *osd_pos, *osd_size, *osd_percent;
    GtkWidget *osd_timeout, *osd_vstep, *osd_bstep, *osd_maxvol;
    GtkWidget *media_label, *media_btn;
    GtkWidget *upd_status, *upd_info, *upd_notes, *upd_check, *upd_install, *upd_spin, *upd_auto;
    NedeRelease rel;
    gboolean rel_valid, upd_busy, loading, auto_check;
    GtkWidget *lang_combo;
    char *initial_lang;
} App;

static App A;

/* ---------------------------------------------------------------- */
/*  paths                                                            */
/* ---------------------------------------------------------------- */

static char *compositor_dir(void) {
    char *neco = g_build_filename(g_get_user_config_dir(), "necompositor", NULL);
    if (g_file_test(neco, G_FILE_TEST_IS_DIR)) return neco;
    g_free(neco);
    return g_build_filename(g_get_user_config_dir(), "labwc", NULL);
}

static char *compositor_file(const char *name) {
    char *dir = compositor_dir();
    char *p = g_build_filename(dir, name, NULL);
    g_free(dir);
    return p;
}

static void reconfigure_compositor(void) {
    char *dir = compositor_dir();
    const char *bin = g_str_has_suffix(dir, "necompositor") ? "necompositor" : "labwc";
    g_free(dir);
    char *argv[] = { (char *)bin, (char *)"--reconfigure", NULL };
    g_spawn_async(NULL, argv, NULL,
                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

/* ---------------------------------------------------------------- */
/*  small UI helpers                                                 */
/* ---------------------------------------------------------------- */

static void set_status(const char *msg) {
    gtk_label_set_text(GTK_LABEL(A.status), msg);
}

static char *rgba_to_hex(const GdkRGBA *c) {
    return g_strdup_printf("#%02x%02x%02x", (int)(c->red * 255.0 + 0.5),
                           (int)(c->green * 255.0 + 0.5), (int)(c->blue * 255.0 + 0.5));
}

static void color_set(GtkWidget *btn, const char *hex) {
    GdkRGBA c;
    if (gdk_rgba_parse(&c, hex)) gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(btn), &c);
}

static char *color_get(GtkWidget *btn) {
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(btn), &c);
    return rgba_to_hex(&c);
}

static GtkWidget *new_grid(void) {
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 10);
    gtk_grid_set_column_spacing(GTK_GRID(g), 18);
    return g;
}

static void add_row(GtkWidget *grid, int row, const char *label, GtkWidget *w) {
    GtkWidget *l = gtk_label_new(label);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_set_hexpand(l, TRUE);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_widget_set_halign(w, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), w, 1, row, 1, 1);
}

static GtkWidget *section_label(const char *text) {
    GtkWidget *l = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(l), m);
    g_free(m);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

static GtkWidget *note_label(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

static GtkWidget *make_page(const char *title, GtkWidget *content) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);

    GtkWidget *h = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<span size='x-large' weight='bold'>%s</span>", title);
    gtk_label_set_markup(GTK_LABEL(h), m);
    g_free(m);
    gtk_widget_set_halign(h, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), content, TRUE, TRUE, 0);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), box);
    return sw;
}

static GtkWidget *color_button(ColorOpt *o) {
    o->btn = gtk_color_button_new();
    gtk_color_button_set_title(GTK_COLOR_BUTTON(o->btn), _(o->label));
    return o->btn;
}

/* ---------------------------------------------------------------- */
/*  media keys -> nedeosd (written into the compositor's rc.xml)     */
/* ---------------------------------------------------------------- */

static const struct { const char *key, *action; } MEDIA_KEYS[] = {
    { "XF86AudioRaiseVolume",  "volume-up"       },
    { "XF86AudioLowerVolume",  "volume-down"     },
    { "XF86AudioMute",         "volume-mute"     },
    { "XF86AudioMicMute",      "mic-mute"        },
    { "XF86MonBrightnessUp",   "brightness-up"   },
    { "XF86MonBrightnessDown", "brightness-down" },
};

#define MEDIA_BEGIN "<!-- NeDE OSD media keys -->"
#define MEDIA_END   "<!-- /NeDE OSD media keys -->"

typedef enum { MK_NONE, MK_SET, MK_CONFLICT } MediaState;

static char *media_keys_block(void) {
    GString *b = g_string_new("    " MEDIA_BEGIN "\n");
    for (int i = 0; i < N_ELEMS(MEDIA_KEYS); i++)
        g_string_append_printf(b,
            "    <keybind key=\"%s\">\n"
            "      <action name=\"Execute\" command=\"nedeosd %s\" />\n"
            "    </keybind>\n", MEDIA_KEYS[i].key, MEDIA_KEYS[i].action);
    g_string_append(b, "    " MEDIA_END "\n");
    return g_string_free(b, FALSE);
}

static MediaState media_keys_state(void) {
    char *path = compositor_file("rc.xml"), *c = NULL;
    MediaState st = MK_NONE;
    if (g_file_get_contents(path, &c, NULL, NULL)) {
        if (strstr(c, MEDIA_BEGIN)) st = MK_SET;
        else if (strstr(c, "XF86Audio") || strstr(c, "XF86MonBrightness")) st = MK_CONFLICT;
        g_free(c);
    }
    g_free(path);
    return st;
}

/* Adds the block to rc.xml (creating the file if it doesn't exist). The
 * previous file is kept as rc.xml.nede-bak. Never touches a file that
 * already binds media keys or doesn't look like a labwc config. */
static gboolean install_media_keys(void) {
    char *path = compositor_file("rc.xml"), *c = NULL, *out = NULL;
    char *blk = media_keys_block();
    gboolean ok = FALSE;

    if (!g_file_get_contents(path, &c, NULL, NULL)) {
        if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
            out = g_strdup_printf("<?xml version=\"1.0\"?>\n<labwc_config>\n"
                                  "  <keyboard>\n    <default />\n%s  </keyboard>\n"
                                  "</labwc_config>\n", blk);
        }
    } else if (!strstr(c, MEDIA_BEGIN) && !strstr(c, "XF86Audio") &&
               !strstr(c, "XF86MonBrightness")) {
        char *at = strstr(c, "</keyboard>");
        if (at) {
            char *head = g_strndup(c, (gsize)(at - c));
            out = g_strconcat(head, blk, at, NULL);
            g_free(head);
        } else if ((at = strstr(c, "</labwc_config>")) != NULL) {
            char *head = g_strndup(c, (gsize)(at - c));
            out = g_strconcat(head, "  <keyboard>\n    <default />\n", blk,
                              "  </keyboard>\n", at, NULL);
            g_free(head);
        }
    }

    if (out) {
        char *dir = g_path_get_dirname(path);
        ok = g_mkdir_with_parents(dir, 0755) == 0;
        if (ok && c) {
            char *bak = g_strconcat(path, ".nede-bak", NULL);
            ok = g_file_set_contents(bak, c, -1, NULL);
            g_free(bak);
        }
        if (ok) ok = g_file_set_contents(path, out, -1, NULL);
        g_free(dir);
    }
    g_free(out); g_free(c); g_free(blk); g_free(path);
    return ok;
}

static void refresh_media_ui(void) {
    MediaState st = media_keys_state();
    gtk_label_set_text(GTK_LABEL(A.media_label),
        st == MK_SET      ? _("Media keys are set up.") :
        st == MK_CONFLICT ? _("rc.xml already binds some media keys. Edit it manually to use nedeosd.") :
                            _("Media keys are not set up: the volume, brightness and "
                              "microphone keys will not show the OSD."));
    gtk_widget_set_sensitive(A.media_btn, st == MK_NONE);
}

static void on_media_keys(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (install_media_keys()) {
        reconfigure_compositor();
        set_status(_("Media keys configured."));
    } else {
        set_status(_("Could not update rc.xml."));
    }
    refresh_media_ui();
}

/* ---------------------------------------------------------------- */
/*  pages                                                            */
/* ---------------------------------------------------------------- */

static GtkWidget *page_appearance(void) {
    GtkWidget *grid = new_grid();
    int r = 0;
    for (int i = 0; i < N_ELEMS(theme_colors); i++)
        add_row(grid, r++, _(theme_colors[i].label), color_button(&theme_colors[i]));

    A.border_spin = gtk_spin_button_new_with_range(0, 10, 1);
    add_row(grid, r++, _("Border width (px)"), A.border_spin);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Windows")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Applied immediately by reloading the compositor.")), FALSE, FALSE, 0);
    return make_page(_("Appearance"), box);
}

static GtkWidget *page_keyboard(void) {
    GtkWidget *grid = new_grid();

    A.layout_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(A.layout_entry), "us,ru");
    gtk_entry_set_width_chars(GTK_ENTRY(A.layout_entry), 18);
    add_row(grid, 0, _("Keyboard layouts"), A.layout_entry);

    A.toggle_combo = gtk_combo_box_text_new();
    for (int i = 0; i < N_ELEMS(XKB_TOGGLES); i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.toggle_combo), XKB_TOGGLES[i].id,
                                  _(XKB_TOGGLES[i].label));
    add_row(grid, 1, _("Switch layout with"), A.toggle_combo);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Layouts are XKB codes separated by commas, for example: us,ru,de. "
                     "Changes take effect after you log in again.")), FALSE, FALSE, 0);
    return make_page(_("Keyboard"), box);
}

static void on_preview(GtkButton *b, gpointer d);

static GtkWidget *page_osd(void) {
    GtkWidget *grid = new_grid();
    int r = 0;

    A.osd_enabled = gtk_switch_new();
    add_row(grid, r++, _("Show on-screen display"), A.osd_enabled);

    A.osd_pos = gtk_combo_box_text_new();
    for (const NedeOsdPosition *p = NEDE_OSD_POSITIONS; p->id; p++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.osd_pos), p->id, _(p->label));
    add_row(grid, r++, _("Position"), A.osd_pos);

    A.osd_size = gtk_combo_box_text_new();
    for (int i = 0; i < 3; i++) {
        char id[2] = { (char)('0' + i), 0 };
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.osd_size), id, _(SIZE_LABELS[i]));
    }
    add_row(grid, r++, _("Size"), A.osd_size);

    A.osd_percent = gtk_switch_new();
    add_row(grid, r++, _("Show percentage"), A.osd_percent);

    A.osd_timeout = gtk_spin_button_new_with_range(300, 10000, 100);
    add_row(grid, r++, _("Display time (ms)"), A.osd_timeout);

    A.osd_vstep = gtk_spin_button_new_with_range(1, 25, 1);
    add_row(grid, r++, _("Volume step (%)"), A.osd_vstep);

    A.osd_bstep = gtk_spin_button_new_with_range(1, 25, 1);
    add_row(grid, r++, _("Brightness step (%)"), A.osd_bstep);

    A.osd_maxvol = gtk_spin_button_new_with_range(100, 150, 5);
    add_row(grid, r++, _("Maximum volume (%)"), A.osd_maxvol);

    GtkWidget *preview = gtk_button_new_with_label(_("Preview"));
    g_signal_connect(preview, "clicked", G_CALLBACK(on_preview), NULL);
    gtk_widget_set_halign(preview, GTK_ALIGN_START);

    A.media_label = note_label("");
    A.media_btn = gtk_button_new_with_label(_("Set up media keys"));
    gtk_widget_set_halign(A.media_btn, GTK_ALIGN_START);
    g_signal_connect(A.media_btn, "clicked", G_CALLBACK(on_media_keys), NULL);

    GtkWidget *sgrid = new_grid();
    for (int i = 0; i < N_ELEMS(switcher_colors); i++)
        add_row(sgrid, i, _(switcher_colors[i].label), color_button(&switcher_colors[i]));

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Volume and brightness popup")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), preview, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Media keys")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), A.media_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.media_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Window switcher (Alt+Tab)")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), sgrid, FALSE, FALSE, 0);
    return make_page(_("On-screen display"), box);
}

static GtkWidget *page_language(void) {
    GtkWidget *grid = new_grid();
    A.lang_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.lang_combo), "auto", _("System default"));
    for (const NedeLang *l = NEDE_LANGS; l->code; l++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.lang_combo), l->code, l->name);
    add_row(grid, 0, _("Interface language"), A.lang_combo);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Applies to all NeDE programs. Settings restarts itself when the "
                     "language changes; the panel and desktop use the new language after "
                     "you log in again.")), FALSE, FALSE, 0);
    return make_page(_("Language"), box);
}

static GtkWidget *page_about(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    char *t = g_strdup_printf("NeDE %s", NEDE_VERSION);
    gtk_box_pack_start(GTK_BOX(box), section_label(t), FALSE, FALSE, 0);
    g_free(t);
    gtk_box_pack_start(GTK_BOX(box), note_label(_("Efficient Desktop Environment")), FALSE, FALSE, 0);

    char *cdir = compositor_dir();
    char *cfg = nede_config_file();
    char *info = g_strdup_printf(_("Compositor config: %s\nNeDE config: %s"), cdir, cfg);
    GtkWidget *l = gtk_label_new(info);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 10);
    g_free(info); g_free(cdir); g_free(cfg);
    return make_page(_("About"), box);
}

/* ---------------------------------------------------------------- */
/*  updates (GitHub releases)                                        */
/* ---------------------------------------------------------------- */

/* Network and unpacking run in a worker thread (GTask); nothing in the
 * thread functions touches GTK. Downloads are only taken from the NeDE
 * repository (see nede-update.h), over https, and the release's own
 * install.sh is run in a terminal where the user enters the sudo password.
 * Nothing runs as root from here. */

static int run_cmd(const char *const *argv, char **out) {
    int status = 0;
    GError *e = NULL;
    GSpawnFlags fl = G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL;
    if (!out) fl |= G_SPAWN_STDOUT_TO_DEV_NULL;
    if (!g_spawn_sync(NULL, (char **)argv, NULL, fl, NULL, NULL, out, NULL, &status, &e)) {
        g_clear_error(&e);
        return -1;                                  /* could not start (not installed?) */
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
}

static gboolean have_program(const char *name) {
    char *f = g_find_program_in_path(name);
    gboolean ok = (f != NULL);
    g_free(f);
    return ok;
}

static void check_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)data; (void)c;
    char *ua = g_strdup_printf("User-Agent: NeDE-Settings/%s", NEDE_VERSION);
    const char *argv[] = { "curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
                           "--connect-timeout", "15", "--max-time", "30",
                           "--max-filesize", "2097152",
                           "-H", ua, "-H", "Accept: application/vnd.github+json",
                           NEDE_API_LATEST, NULL };
    char *body = NULL;
    int rc = run_cmd(argv, &body);
    g_free(ua);

    if (rc == -1) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                                _("curl was not found. Install curl to check for updates."));
    } else if (rc != 0 || !body) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED,
                                _("Could not reach GitHub (curl error %d)."), rc);
    } else {
        NedeRelease *r = g_new0(NedeRelease, 1);
        char *err = NULL;
        if (nede_release_parse(body, strlen(body), have_program("unzip"), r, &err)) {
            g_task_return_pointer(task, r, NULL);
            g_free(body);
            return;
        }
        g_free(err);
        g_free(r);
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                                _("Unexpected answer from GitHub."));
    }
    g_free(body);
}

static void upd_set_busy(gboolean busy) {
    A.upd_busy = busy;
    gtk_widget_set_sensitive(A.upd_check, !busy);
    gtk_widget_set_sensitive(A.upd_install, !busy && A.rel_valid);
    if (busy) gtk_spinner_start(GTK_SPINNER(A.upd_spin));
    else      gtk_spinner_stop(GTK_SPINNER(A.upd_spin));
    gtk_widget_set_visible(A.upd_spin, busy);
}

static void upd_show_release(void) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(A.upd_notes));
    gtk_text_buffer_set_text(buf, A.rel.notes ? A.rel.notes : "", -1);

    char *msg;
    if (nede_version_cmp(A.rel.version, NEDE_VERSION) > 0) {
        msg = g_strdup_printf(_("Version %s is available."), A.rel.version);
        gtk_label_set_text(GTK_LABEL(A.upd_info), A.rel.sha256
            ? _("The download is verified with its published SHA-256 checksum.")
            : _("This release publishes no checksum; the download is protected by HTTPS only."));
    } else {
        msg = g_strdup_printf(_("You are up to date (version %s)."), NEDE_VERSION);
        gtk_label_set_text(GTK_LABEL(A.upd_info), "");
        A.rel_valid = FALSE;                           /* nothing to install */
    }
    gtk_label_set_text(GTK_LABEL(A.upd_status), msg);
    g_free(msg);
}

static void check_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src;
    gboolean silent = GPOINTER_TO_INT(user);
    GError *err = NULL;
    NedeRelease *r = g_task_propagate_pointer(G_TASK(res), &err);

    if (r) {
        nede_release_clear(&A.rel);
        A.rel = *r;
        g_free(r);
        A.rel_valid = TRUE;
        upd_show_release();
    } else {
        A.rel_valid = FALSE;
        gtk_label_set_text(GTK_LABEL(A.upd_status), silent ? "" : (err ? err->message : ""));
        gtk_label_set_text(GTK_LABEL(A.upd_info), "");
    }
    g_clear_error(&err);
    upd_set_busy(FALSE);
}

static void start_check(gboolean silent) {
    if (A.upd_busy) return;
    A.rel_valid = FALSE;
    upd_set_busy(TRUE);
    gtk_label_set_text(GTK_LABEL(A.upd_status), silent ? "" : _("Checking for updates…"));
    gtk_label_set_text(GTK_LABEL(A.upd_info), "");
    GTask *t = g_task_new(NULL, NULL, check_done, GINT_TO_POINTER(silent));
    g_task_run_in_thread(t, check_thread);
    g_object_unref(t);
}

/* ---- download + unpack ---- */

typedef struct { char *url, *name, *tag, *sha256; gboolean zip; } InstJob;

static void inst_job_free(gpointer p) {
    InstJob *j = p;
    g_free(j->url); g_free(j->name); g_free(j->tag); g_free(j->sha256);
    g_free(j);
}

/* directory that contains install.sh: src/ or one level below */
static char *find_installer_dir(const char *src) {
    char *direct = g_build_filename(src, "install.sh", NULL);
    gboolean ok = g_file_test(direct, G_FILE_TEST_IS_REGULAR) && !g_file_test(direct, G_FILE_TEST_IS_SYMLINK);
    g_free(direct);
    if (ok) return g_strdup(src);

    GDir *d = g_dir_open(src, 0, NULL);
    if (!d) return NULL;
    char *found = NULL;
    const char *n;
    while (!found && (n = g_dir_read_name(d))) {
        char *sub = g_build_filename(src, n, NULL);
        char *inst = g_build_filename(sub, "install.sh", NULL);
        if (g_file_test(sub, G_FILE_TEST_IS_DIR) && !g_file_test(sub, G_FILE_TEST_IS_SYMLINK) &&
            g_file_test(inst, G_FILE_TEST_IS_REGULAR) && !g_file_test(inst, G_FILE_TEST_IS_SYMLINK))
            found = g_strdup(sub);
        g_free(inst);
        g_free(sub);
    }
    g_dir_close(d);
    return found;
}

static void install_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)c;
    InstJob *j = data;
    char *base = g_build_filename(g_get_user_cache_dir(), "nede", "update", j->tag, NULL);
    char *file = g_build_filename(base, j->name, NULL);
    char *unpack = g_build_filename(base, "src", NULL);
    char *ua = g_strdup_printf("User-Agent: NeDE-Settings/%s", NEDE_VERSION);
    const char *msg = NULL;

    const char *rm[] = { "rm", "-rf", "--", base, NULL };
    run_cmd(rm, NULL);
    if (g_mkdir_with_parents(unpack, 0700) != 0) msg = _("Download failed.");

    if (!msg) {
        const char *dl[] = { "curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
                             "--connect-timeout", "15", "--max-time", "900",
                             "--max-filesize", "524288000", "-H", ua, "-o", file, j->url, NULL };
        if (run_cmd(dl, NULL) != 0 || !g_file_test(file, G_FILE_TEST_IS_REGULAR)) msg = _("Download failed.");
    }
    if (!msg && j->sha256) {
        char *h = nede_sha256_file(file);
        if (!h || g_ascii_strcasecmp(h, j->sha256) != 0) {
            g_unlink(file);
            msg = _("Checksum mismatch: the downloaded file was removed.");
        }
        g_free(h);
    }
    if (!msg) {
        const char *tar[] = { "tar", "-xzf", file, "--no-same-owner", "-C", unpack, NULL };
        const char *unz[] = { "unzip", "-q", "-o", file, "-d", unpack, NULL };
        if (run_cmd(j->zip ? unz : tar, NULL) != 0) msg = _("Could not unpack the archive.");
    }

    char *dir = NULL;
    if (!msg) {
        dir = find_installer_dir(unpack);
        if (!dir) msg = _("install.sh was not found in the archive.");
    }

    if (msg) g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", msg);
    else     g_task_return_pointer(task, dir, g_free);
    g_free(ua); g_free(unpack); g_free(file); g_free(base);
}

/* Runs <dir>/install.sh in a terminal emulator so the user sees what it
 * does and can enter the sudo password. */
static gboolean launch_in_terminal(const char *dir) {
    static const struct { const char *bin; const char *flag; } TERMS[] = {
        { "foot", NULL }, { "kitty", NULL }, { "alacritty", "-e" }, { "xfce4-terminal", "-x" },
        { "gnome-terminal", "--" }, { "konsole", "-e" }, { "nedeterminal", "-e" },
        { "xterm", "-e" }, { "x-terminal-emulator", "-e" },
    };
    const char *script = "cd \"$1\" || exit 1; bash ./install.sh; st=$?; echo; read -r -p \"$2\" _; exit $st";
    for (int i = 0; i < N_ELEMS(TERMS); i++) {
        if (!have_program(TERMS[i].bin)) continue;
        GPtrArray *a = g_ptr_array_new();
        g_ptr_array_add(a, (gpointer)TERMS[i].bin);
        if (TERMS[i].flag) g_ptr_array_add(a, (gpointer)TERMS[i].flag);
        g_ptr_array_add(a, (gpointer)"bash");
        g_ptr_array_add(a, (gpointer)"-c");
        g_ptr_array_add(a, (gpointer)script);
        g_ptr_array_add(a, (gpointer)"nede-update");
        g_ptr_array_add(a, (gpointer)dir);
        g_ptr_array_add(a, (gpointer)_("Press Enter to close this window"));
        g_ptr_array_add(a, NULL);
        gboolean ok = g_spawn_async(NULL, (char **)a->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
        g_ptr_array_free(a, TRUE);
        if (ok) return TRUE;
    }
    return FALSE;
}

static void install_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src; (void)user;
    GError *err = NULL;
    char *dir = g_task_propagate_pointer(G_TASK(res), &err);
    upd_set_busy(FALSE);

    if (!dir) {
        gtk_label_set_text(GTK_LABEL(A.upd_status), err ? err->message : _("Download failed."));
        g_clear_error(&err);
        return;
    }
    if (launch_in_terminal(dir)) {
        gtk_label_set_text(GTK_LABEL(A.upd_status), _("The installer is running in a terminal window."));
        gtk_label_set_text(GTK_LABEL(A.upd_info), _("Log out and in again when it has finished."));
    } else {
        char *q = g_shell_quote(dir);
        char *cmd = g_strdup_printf("cd %s && ./install.sh", q);
        char *m = g_strdup_printf(_("No terminal emulator found. Run this in a terminal:\n%s"), cmd);
        gtk_label_set_text(GTK_LABEL(A.upd_status), m);
        g_free(m); g_free(cmd); g_free(q);
    }
    g_free(dir);
}

static void on_upd_check(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    start_check(FALSE);
}

static void on_upd_install(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (!A.rel_valid || A.upd_busy) return;

    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(A.win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                            GTK_BUTTONS_NONE, _("Install NeDE %s?"), A.rel.version);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s",
        _("The release is downloaded, then its installer runs in a terminal window and asks "
          "for your password (sudo)."));
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Install"), GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
    gboolean go = gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dlg);
    if (!go) return;

    InstJob *j = g_new0(InstJob, 1);
    j->url = g_strdup(A.rel.dl_url);
    j->name = g_strdup(A.rel.dl_name);
    j->tag = g_strdup(A.rel.tag);
    j->sha256 = g_strdup(A.rel.sha256);
    j->zip = A.rel.is_zip;

    upd_set_busy(TRUE);
    char *m = g_strdup_printf(_("Downloading %s…"), A.rel.dl_name);
    gtk_label_set_text(GTK_LABEL(A.upd_status), m);
    g_free(m);
    GTask *t = g_task_new(NULL, NULL, install_done, NULL);
    g_task_set_task_data(t, j, inst_job_free);
    g_task_run_in_thread(t, install_thread);
    g_object_unref(t);
}

static void on_upd_auto(GObject *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    if (A.loading) return;
    GKeyFile *kf = nede_config_load();
    g_key_file_set_boolean(kf, "Updates", "auto_check", gtk_switch_get_active(GTK_SWITCH(sw)));
    nede_config_save(kf);
    g_key_file_free(kf);
}

static GtkWidget *page_updates(void) {
    GtkWidget *grid = new_grid();
    GtkWidget *ver = gtk_label_new(NEDE_VERSION);
    gtk_label_set_selectable(GTK_LABEL(ver), TRUE);
    add_row(grid, 0, _("Installed version"), ver);

    A.upd_auto = gtk_switch_new();
    g_signal_connect(A.upd_auto, "notify::active", G_CALLBACK(on_upd_auto), NULL);
    add_row(grid, 1, _("Check for updates when Settings starts"), A.upd_auto);

    A.upd_check = gtk_button_new_with_label(_("Check for updates"));
    g_signal_connect(A.upd_check, "clicked", G_CALLBACK(on_upd_check), NULL);
    A.upd_spin = gtk_spinner_new();
    gtk_widget_set_no_show_all(A.upd_spin, TRUE);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(row), A.upd_check, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), A.upd_spin, FALSE, FALSE, 0);

    A.upd_status = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(A.upd_status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(A.upd_status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(A.upd_status), 0.0f);
    A.upd_info = note_label("");

    A.upd_notes = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(A.upd_notes), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(A.upd_notes), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(A.upd_notes), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(A.upd_notes), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(A.upd_notes), 8);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_widget_set_size_request(sw, -1, 150);
    gtk_container_add(GTK_CONTAINER(sw), A.upd_notes);

    A.upd_install = gtk_button_new_with_label(_("Download and install"));
    gtk_style_context_add_class(gtk_widget_get_style_context(A.upd_install), "suggested-action");
    gtk_widget_set_sensitive(A.upd_install, FALSE);
    gtk_widget_set_halign(A.upd_install, GTK_ALIGN_START);
    g_signal_connect(A.upd_install, "clicked", G_CALLBACK(on_upd_install), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.upd_status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.upd_info, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Release notes")), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.upd_install, FALSE, FALSE, 0);
    return make_page(_("Updates"), box);
}

#include "netpages.h"

/* ---------------------------------------------------------------- */
/*  load (files -> widgets)                                          */
/* ---------------------------------------------------------------- */

static void load_colors(NedeLineFile *lf, ColorOpt *opts, int n) {
    for (int i = 0; i < n; i++) {
        char *v = nede_lf_get(lf, opts[i].key, ':');
        color_set(opts[i].btn, v ? v : opts[i].def);
        g_free(v);
    }
}

static void load_all(void) {
    /* themerc-override */
    char *tp = compositor_file("themerc-override");
    NedeLineFile *theme = nede_lf_load(tp);
    g_free(tp);
    load_colors(theme, theme_colors, N_ELEMS(theme_colors));
    load_colors(theme, switcher_colors, N_ELEMS(switcher_colors));
    char *bw = nede_lf_get(theme, "border.width", ':');
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.border_spin), bw ? atoi(bw) : 1);
    g_free(bw);
    nede_lf_free(theme);

    /* environment */
    char *ep = compositor_file("environment");
    NedeLineFile *env = nede_lf_load(ep);
    g_free(ep);
    char *layout = nede_lf_get(env, "XKB_DEFAULT_LAYOUT", '=');
    gtk_entry_set_text(GTK_ENTRY(A.layout_entry), layout ? layout : "");
    g_free(layout);

    char *opts = nede_lf_get(env, "XKB_DEFAULT_OPTIONS", '=');
    gboolean matched = FALSE;
    if (!opts || !*opts) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.toggle_combo), "none");
        matched = TRUE;
    } else {
        matched = gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.toggle_combo), opts);
    }
    if (!matched) {   /* user-written options we don't model: keep them as they are */
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.toggle_combo), "__keep",
                                  _("Custom (unchanged)"));
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.toggle_combo), "__keep");
    }
    g_free(opts);
    nede_lf_free(env);

    /* nede.conf */
    GKeyFile *kf = nede_config_load();
    NedeOsdConfig oc = {0};
    nede_osd_config_load(kf, &oc);
    gtk_switch_set_active(GTK_SWITCH(A.osd_enabled), oc.enabled);
    gtk_switch_set_active(GTK_SWITCH(A.osd_percent), oc.show_percent);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.osd_pos), oc.position);
    char sid[2] = { (char)('0' + oc.size), 0 };
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.osd_size), sid);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_timeout), oc.timeout);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_vstep), oc.volume_step);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_bstep), oc.brightness_step);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_maxvol), oc.max_volume);
    nede_osd_config_clear(&oc);

    A.loading = TRUE;
    A.auto_check = nede_cfg_bool(kf, "Updates", "auto_check", FALSE);
    gtk_switch_set_active(GTK_SWITCH(A.upd_auto), A.auto_check);
    A.loading = FALSE;

    A.initial_lang = nede_cfg_str(kf, "General", "language", "auto");
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.lang_combo), A.initial_lang))
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.lang_combo), "auto");
    g_key_file_free(kf);
}

/* ---------------------------------------------------------------- */
/*  apply (widgets -> files)                                         */
/* ---------------------------------------------------------------- */

static void save_colors(NedeLineFile *lf, ColorOpt *opts, int n) {
    for (int i = 0; i < n; i++) {
        char *hex = color_get(opts[i].btn);
        char *cur = nede_lf_get(lf, opts[i].key, ':');
        /* don't pin keys the user never customised */
        if (cur || g_ascii_strcasecmp(hex, opts[i].def) != 0)
            nede_lf_set(lf, opts[i].key, ':', hex);
        g_free(cur);
        g_free(hex);
    }
}

static gboolean apply_theme(void) {
    char *tp = compositor_file("themerc-override");
    NedeLineFile *lf = nede_lf_load(tp);
    g_free(tp);

    save_colors(lf, theme_colors, N_ELEMS(theme_colors));
    save_colors(lf, switcher_colors, N_ELEMS(switcher_colors));

    int bw = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.border_spin));
    char *cur = nede_lf_get(lf, "border.width", ':');
    if (cur || bw != 1) {
        char v[16];
        g_snprintf(v, sizeof v, "%d", bw);
        nede_lf_set(lf, "border.width", ':', v);
    }
    g_free(cur);

    gboolean ok = nede_lf_save(lf);
    nede_lf_free(lf);
    return ok;
}

static gboolean valid_xkb(const char *s) {
    for (; *s; s++)
        if (!(g_ascii_isalnum(*s) || strchr(",()_-", *s))) return FALSE;
    return TRUE;
}

static gboolean apply_keyboard(void) {
    char *layout = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(A.layout_entry))));
    if (!valid_xkb(layout)) {
        set_status(_("Invalid layout list. Use letters, commas and brackets only."));
        g_free(layout);
        return FALSE;
    }

    char *ep = compositor_file("environment");
    NedeLineFile *env = nede_lf_load(ep);
    g_free(ep);

    if (*layout) nede_lf_set(env, "XKB_DEFAULT_LAYOUT", '=', layout);
    else         nede_lf_unset(env, "XKB_DEFAULT_LAYOUT", '=');

    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.toggle_combo));
    if (id && g_strcmp0(id, "__keep") != 0) {
        if (g_strcmp0(id, "none") != 0) nede_lf_set(env, "XKB_DEFAULT_OPTIONS", '=', id);
        else                            nede_lf_unset(env, "XKB_DEFAULT_OPTIONS", '=');
    }

    gboolean ok = nede_lf_save(env);
    nede_lf_free(env);
    g_free(layout);
    return ok;
}

static gboolean apply_nede_conf(char **new_lang) {
    GKeyFile *kf = nede_config_load();

    NedeOsdConfig oc;
    nede_osd_config_defaults(&oc);
    oc.enabled = gtk_switch_get_active(GTK_SWITCH(A.osd_enabled));
    oc.show_percent = gtk_switch_get_active(GTK_SWITCH(A.osd_percent));
    const char *pos = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.osd_pos));
    if (pos) { g_free(oc.position); oc.position = g_strdup(pos); }
    const char *sz = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.osd_size));
    oc.size = sz ? atoi(sz) : 1;
    oc.timeout = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.osd_timeout));
    oc.volume_step = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.osd_vstep));
    oc.brightness_step = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.osd_bstep));
    oc.max_volume = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.osd_maxvol));
    nede_osd_config_store(kf, &oc);
    nede_osd_config_clear(&oc);

    const char *lang = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.lang_combo));
    *new_lang = g_strdup(lang ? lang : "auto");
    g_key_file_set_string(kf, "General", "language", *new_lang);

    gboolean ok = nede_config_save(kf);
    g_key_file_free(kf);
    return ok;
}

static void restart_self(void) {
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(A.stack));
    char *arg = g_strdup_printf("--page=%s", page ? page : "language");
    char *argv[] = { exe ? exe : (char *)"nedesettings", arg, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    g_free(arg);
    g_free(exe);
    gtk_main_quit();
}

static gboolean apply_all(gboolean allow_restart) {
    char *lang = NULL;
    gboolean ok = apply_nede_conf(&lang);
    ok = apply_theme() && ok;
    if (!apply_keyboard()) { g_free(lang); return FALSE; }   /* status already set */
    reconfigure_compositor();

    if (!ok) {
        set_status(_("Could not write some configuration files."));
    } else if (allow_restart && g_strcmp0(lang, A.initial_lang) != 0) {
        g_free(lang);
        restart_self();
        return TRUE;
    } else {
        set_status(_("Settings applied."));
    }
    g_free(lang);
    return ok;
}

/* ---------------------------------------------------------------- */
/*  callbacks                                                        */
/* ---------------------------------------------------------------- */

static void on_apply(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    apply_all(TRUE);
}

static void on_preview(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (!apply_all(FALSE)) return;
    char *argv[] = { (char *)"nedeosd", (char *)"show", (char *)"--icon",
                     (char *)"audio-volume-high-symbolic", (char *)"--value",
                     (char *)"60", NULL };
    GError *err = NULL;
    if (!g_spawn_async(NULL, argv, NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                       NULL, NULL, NULL, &err)) {
        set_status(_("Could not start nedeosd."));
        g_clear_error(&err);
    }
}

static void on_reset(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(A.stack));
    if (g_strcmp0(page, "appearance") == 0) {
        for (int i = 0; i < N_ELEMS(theme_colors); i++) color_set(theme_colors[i].btn, theme_colors[i].def);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.border_spin), 1);
    } else if (g_strcmp0(page, "keyboard") == 0) {
        gtk_entry_set_text(GTK_ENTRY(A.layout_entry), "");
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.toggle_combo), "none");
    } else if (g_strcmp0(page, "osd") == 0) {
        NedeOsdConfig oc;
        nede_osd_config_defaults(&oc);
        gtk_switch_set_active(GTK_SWITCH(A.osd_enabled), oc.enabled);
        gtk_switch_set_active(GTK_SWITCH(A.osd_percent), oc.show_percent);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.osd_pos), oc.position);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.osd_size), "1");
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_timeout), oc.timeout);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_vstep), oc.volume_step);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_bstep), oc.brightness_step);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.osd_maxvol), oc.max_volume);
        for (int i = 0; i < N_ELEMS(switcher_colors); i++)
            color_set(switcher_colors[i].btn, switcher_colors[i].def);
        nede_osd_config_clear(&oc);
    } else if (g_strcmp0(page, "language") == 0) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.lang_combo), "auto");
    } else {
        return;
    }
    set_status(_("Defaults restored. Press Apply to save."));
}

/* ---------------------------------------------------------------- */
/*  main                                                             */
/* ---------------------------------------------------------------- */

static void build_ui(void) {
    A.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(A.win), _("NeDE Settings"));
    gtk_window_set_icon_name(GTK_WINDOW(A.win), "preferences-system");
    gtk_window_set_default_size(GTK_WINDOW(A.win), 780, 540);
    g_signal_connect(A.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    A.stack = gtk_stack_new();
    gtk_stack_add_titled(GTK_STACK(A.stack), page_appearance(), "appearance", _("Appearance"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_keyboard(),   "keyboard",   _("Keyboard"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_sound(),      "sound",      _("Sound"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_wifi(),       "wifi",       _("Wi-Fi"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_bluetooth(),  "bluetooth",  _("Bluetooth"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_osd(),        "osd",        _("On-screen display"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_language(),   "language",   _("Language"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_updates(),    "updates",    _("Updates"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_about(),      "about",      _("About"));

    g_signal_connect(A.stack, "notify::visible-child-name", G_CALLBACK(on_stack_page), NULL);

    GtkWidget *sidebar = gtk_stack_sidebar_new();
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(A.stack));

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(hbox), sidebar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), A.stack, TRUE, TRUE, 0);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    A.action_bar = bar;
    gtk_container_set_border_width(GTK_CONTAINER(bar), 10);
    GtkWidget *reset = gtk_button_new_with_label(_("Restore defaults"));
    GtkWidget *apply = gtk_button_new_with_label(_("Apply"));
    gtk_style_context_add_class(gtk_widget_get_style_context(apply), "suggested-action");
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset), NULL);
    g_signal_connect(apply, "clicked", G_CALLBACK(on_apply), NULL);
    A.status = gtk_label_new("");
    gtk_widget_set_halign(A.status, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(bar), reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), A.status, TRUE, TRUE, 8);
    gtk_box_pack_end(GTK_BOX(bar), apply, FALSE, FALSE, 0);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(vbox), hbox, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(A.win), vbox);
}

int main(int argc, char **argv) {
    nede_i18n_init();
    gtk_disable_setlocale();
    gtk_init(&argc, &argv);

    const char *page = NULL;
    for (int i = 1; i < argc; i++)
        if (g_str_has_prefix(argv[i], "--page=")) page = argv[i] + 7;

    build_ui();
    load_all();
    refresh_media_ui();
    gtk_widget_show_all(A.win);
    if (page) gtk_stack_set_visible_child_name(GTK_STACK(A.stack), page);
    on_stack_page(NULL, NULL, NULL);          /* Apply bar for the first page; refresh network pages */
    if (A.auto_check) start_check(TRUE);

    gtk_main();
    g_free(A.initial_lang);
    nede_release_clear(&A.rel);
    return 0;
}
