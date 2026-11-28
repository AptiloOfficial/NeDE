/*
 * nedesettings — NeDE Settings.
 *
 * Pages: Appearance, Keyboard, OSD, Language, About.
 *
 * What is written where:
 *   ~/.config/nede/nede.conf                 [General] language, [OSD] ...
 *   ~/.config/<compositor>/themerc-override  window colours, Alt+Tab (osd.*)
 *   ~/.config/<compositor>/environment       XKB_DEFAULT_LAYOUT / _OPTIONS
 * where <compositor> is necompositor if ~/.config/necompositor exists,
 * otherwise labwc. Only the keys managed here are touched; everything else
 * the user wrote in those files is preserved.
 *
 * Usage: nedesettings [--page=appearance|keyboard|osd|language|about]
 */

#include <gtk/gtk.h>
#include <stdlib.h>
#include <string.h>

#include "../common/nede-common.h"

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
    GtkWidget *win, *stack, *status;
    GtkWidget *border_spin;
    GtkWidget *layout_entry, *toggle_combo;
    GtkWidget *osd_enabled, *osd_pos, *osd_size, *osd_percent;
    GtkWidget *osd_timeout, *osd_vstep, *osd_bstep, *osd_maxvol;
    GtkWidget *media_label, *media_btn;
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
        note_label(_("Applies to NeDE Settings and NeDE OSD. Settings restarts "
                     "itself when the language changes.")), FALSE, FALSE, 0);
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
    gtk_stack_add_titled(GTK_STACK(A.stack), page_osd(),        "osd",        _("On-screen display"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_language(),   "language",   _("Language"));
    gtk_stack_add_titled(GTK_STACK(A.stack), page_about(),      "about",      _("About"));

    GtkWidget *sidebar = gtk_stack_sidebar_new();
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(sidebar), GTK_STACK(A.stack));

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(hbox), sidebar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hbox), A.stack, TRUE, TRUE, 0);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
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

    gtk_main();
    g_free(A.initial_lang);
    return 0;
}
