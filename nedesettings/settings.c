/*
 * nedesettings — NeDE Settings.
 *
 * Sidebar groups and pages:
 *   Connections     Wi-Fi, Bluetooth, Sound and audio
 *   Appearance      Appearance and personalization (tabs: Windows, Wallpaper,
 *                   Panel, Desktop, Terminal)
 *   Security        Login (ReltenDM) — placeholder, comes later
 *   System          Keyboard, On-screen display, Language, About
 *   Software update NeDE and System (tabs: NeDE, System)
 *
 * What is written where:
 *   ~/.config/nede/nede.conf                 [General] language, [OSD], [Panel],
 *                                            [Desktop] (+ wallpaper), [Terminal]
 *   ~/.config/<compositor>/themerc-override  window colours, Alt+Tab (osd.*)
 *   ~/.config/<compositor>/environment       XKB_DEFAULT_LAYOUT / _OPTIONS
 * where <compositor> is necompositor if ~/.config/necompositor exists,
 * otherwise labwc. Only the keys managed here are touched; everything else
 * the user wrote in those files is preserved.
 *
 * Applying: the panel and the desktop are restarted when their settings change,
 * the wallpaper is re-applied with nede-wallpaper, open terminals follow
 * nede.conf by themselves.
 *
 * Usage: nedesettings [--page=wifi|bluetooth|sound|appearance|security|keyboard|osd|
 *                             language|about|updates] [--tab=windows|wallpaper|panel|
 *                             desktop|terminal|nede|system]
 */

#include <gtk/gtk.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/utsname.h>

#include "../common/nede-common.h"
#include "../common/nede-term.h"
#include "../common/nede-update.h"
#include "../common/nede-theme.h"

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

/* "Dark" preset of the window colours; "Light" is the labwc default (the .def values above) */
static const char *const DARK_WINDOW_COLORS[]   = { "#313244", "#1e1e2e", "#cdd6f4", "#7f849c", "#585b70", "#313244" };
static const char *const DARK_SWITCHER_COLORS[] = { "#1e1e2e", "#585b70", "#cdd6f4" };
_Static_assert(sizeof DARK_WINDOW_COLORS / sizeof *DARK_WINDOW_COLORS ==
               sizeof theme_colors / sizeof *theme_colors, "dark window preset must match theme_colors");
_Static_assert(sizeof DARK_SWITCHER_COLORS / sizeof *DARK_SWITCHER_COLORS ==
               sizeof switcher_colors / sizeof *switcher_colors, "dark switcher preset must match switcher_colors");

#define THEME_DEFAULT "__default"      /* combo id: no theme chosen, use the default one */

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
    GtkWidget *anim_switch;      /* NeCompositor animations (NECO_ANIMATIONS) */
    GtkWidget *th_scheme, *th_gtk, *th_wm;   /* theme tab: colour scheme, GTK theme, window theme */
    gboolean th_loading;                     /* set while load_all() fills the theme tab */
    GtkWidget *osd_enabled, *osd_pos, *osd_size, *osd_percent;
    GtkWidget *osd_timeout, *osd_vstep, *osd_bstep, *osd_maxvol;
    GtkWidget *media_label, *media_btn;
    GtkWidget *upd_status, *upd_info, *upd_notes, *upd_check, *upd_install, *upd_spin, *upd_auto;
    NedeRelease rel;
    gboolean rel_valid, upd_busy, loading, auto_check;
    GtkWidget *lang_combo;
    char *initial_lang;
    /* sidebar + inner tabs */
    GtkWidget *nav, *app_stack, *upd_stack;
    gboolean nav_sync;
    /* wallpaper */
    GtkWidget *wp_chooser, *wp_mode, *wp_color, *wp_preview;
    /* panel */
    GtkWidget *pn_pos, *pn_height, *pn_24h, *pn_sec, *pn_date, *pn_vol, *pn_bat, *pn_net;
    /* desktop */
    GtkWidget *dk_icons, *dk_trash, *dk_labels, *dk_size, *dk_cols, *dk_color;
    /* terminal */
    GtkWidget *tm_font, *tm_scheme, *tm_scroll, *tm_cursor, *tm_blink, *tm_opacity,
              *tm_shell, *tm_confirm;
    /* system updates */
    GtkWidget *sys_status, *sys_info, *sys_notes, *sys_check, *sys_install, *sys_spin;
    gboolean sys_busy;
} App;

static App A;

static gboolean apply_all_hook(void);
static int run_cmd(const char *const *argv, char **out);
static gboolean have_program(const char *name);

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

static gboolean using_necompositor(void) {
    char *dir = compositor_dir();
    gboolean neco = g_str_has_suffix(dir, "necompositor");
    g_free(dir);
    return neco;
}

/* NECO_ANIMATIONS=off|0|no|false turns the compositor animations off (anything else: on) */
static gboolean env_value_is_off(const char *v) {
    if (!v) return FALSE;
    return !g_ascii_strcasecmp(v, "off") || !g_ascii_strcasecmp(v, "0") ||
           !g_ascii_strcasecmp(v, "no")  || !g_ascii_strcasecmp(v, "false");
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

/* A tab of a page that has inner tabs: padded, scrollable. */
static GtkWidget *tab_wrap(GtkWidget *content) {
    gtk_widget_set_margin_top(content, 14);
    gtk_widget_set_margin_bottom(content, 6);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), content);
    return sw;
}

/* Page = title + tab switcher + stack of tabs. *stack_out receives the inner stack. */
static GtkWidget *tabbed_page(const char *title, GtkWidget **stack_out) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);

    GtkWidget *h = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<span size='x-large' weight='bold'>%s</span>", title);
    gtk_label_set_markup(GTK_LABEL(h), m);
    g_free(m);
    gtk_widget_set_halign(h, GTK_ALIGN_START);

    GtkWidget *stack = gtk_stack_new();
    GtkWidget *sw = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(stack));
    gtk_widget_set_halign(sw, GTK_ALIGN_START);

    gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), sw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), stack, TRUE, TRUE, 0);
    *stack_out = stack;
    return box;
}

static gboolean mono_filter(const PangoFontFamily *fam, const PangoFontFace *face, gpointer d) {
    (void)face; (void)d;
    return pango_font_family_is_monospace((PangoFontFamily *)fam);
}

#define DEFAULT_WALLPAPER "/usr/share/images/desktop-base/default"

/* ---- Windows ---- */

/* Light / dark for everything that can be set from here: window colours and the terminal scheme.
 * The GTK dark flag and the launcher follow when the settings are applied. */
static void scheme_preset(gboolean dark) {
    for (int i = 0; i < N_ELEMS(theme_colors); i++)
        color_set(theme_colors[i].btn, dark ? DARK_WINDOW_COLORS[i] : theme_colors[i].def);
    for (int i = 0; i < N_ELEMS(switcher_colors); i++)
        color_set(switcher_colors[i].btn, dark ? DARK_SWITCHER_COLORS[i] : switcher_colors[i].def);
    if (A.tm_scheme)
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.tm_scheme), dark ? "nede-dark" : "nede-light");
}

static void on_scheme_changed(GtkComboBox *c, gpointer d) {
    (void)d;
    if (A.th_loading) return;
    const char *id = gtk_combo_box_get_active_id(c);
    if (!g_strcmp0(id, "light"))     scheme_preset(FALSE);
    else if (!g_strcmp0(id, "dark")) scheme_preset(TRUE);
}

/* "Default" + the installed themes that contain `probe` */
static GtkWidget *theme_combo(const char *probe) {
    GtkWidget *c = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), THEME_DEFAULT, _("Default"));
    GPtrArray *names = nede_theme_list(probe);
    for (guint i = 0; i < names->len; i++) {
        const char *n = g_ptr_array_index(names, i);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), n, n);
    }
    g_ptr_array_unref(names);
    return c;
}

/* A theme that is set but not installed any more is added to the list, so it is not lost */
static void theme_combo_select(GtkWidget *c, const char *id) {
    if (!id) id = THEME_DEFAULT;
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), id)) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), id, id);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), id);
    }
}

static GtkWidget *tab_theme(void) {
    GtkWidget *grid = new_grid();
    int r = 0;

    A.th_scheme = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.th_scheme), "__keep", _("Custom (unchanged)"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.th_scheme), "light",  _("Light"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.th_scheme), "dark",   _("Dark"));
    g_signal_connect(A.th_scheme, "changed", G_CALLBACK(on_scheme_changed), NULL);
    add_row(grid, r++, _("Color scheme"), A.th_scheme);

    A.th_gtk = theme_combo("gtk-3.0/gtk.css");
    add_row(grid, r++, _("Application theme (GTK)"), A.th_gtk);

    A.th_wm = theme_combo("openbox-3/themerc");
    add_row(grid, r++, _("Window theme"), A.th_wm);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("The color scheme sets the colors of windows, the launcher and the terminal, and makes applications "
                     "use their light or dark variant. Fine-tune the colors afterwards in the Windows and Terminal tabs.")),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Applying a theme restarts the panel and the desktop; applications that are already open keep "
                     "their old look until restarted. Colors set in the Windows tab override the window theme.")),
        FALSE, FALSE, 0);
    return tab_wrap(box);
}

static GtkWidget *tab_windows(void) {
    GtkWidget *grid = new_grid();
    int r = 0;
    for (int i = 0; i < N_ELEMS(theme_colors); i++)
        add_row(grid, r++, _(theme_colors[i].label), color_button(&theme_colors[i]));

    A.border_spin = gtk_spin_button_new_with_range(0, 10, 1);
    add_row(grid, r++, _("Border width (px)"), A.border_spin);

    A.anim_switch = gtk_switch_new();
    add_row(grid, r++, _("Animations"), A.anim_switch);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Windows")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Applied immediately by reloading the compositor.")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Animations (fades of windows and menus) take effect the next time the compositor starts. Turn them off on slow hardware.")),
        FALSE, FALSE, 0);
    return tab_wrap(box);
}

/* ---- Wallpaper ---- */

static void wp_update_preview(void) {
    const int W = 256, H = 144;
    char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(A.wp_chooser));
    const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.wp_mode));
    GdkPixbuf *pb = NULL;

    if (g_strcmp0(mode, "solid_color") != 0) {
        const char *src = path ? path : (g_file_test(DEFAULT_WALLPAPER, G_FILE_TEST_IS_REGULAR)
                                         ? DEFAULT_WALLPAPER : NULL);
        if (src) pb = gdk_pixbuf_new_from_file_at_scale(src, W, H, TRUE, NULL);
    }
    if (!pb) {
        GdkRGBA c;
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(A.wp_color), &c);
        pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, W, H);
        if (pb)
            gdk_pixbuf_fill(pb, ((guint32)(c.red * 255 + 0.5) << 24) | ((guint32)(c.green * 255 + 0.5) << 16) |
                                ((guint32)(c.blue * 255 + 0.5) << 8) | 0xff);
    }
    if (pb) {
        gtk_image_set_from_pixbuf(GTK_IMAGE(A.wp_preview), pb);
        g_object_unref(pb);
    }
    g_free(path);
}

static void on_wp_changed(GtkWidget *w, gpointer d) { (void)w; (void)d; wp_update_preview(); }

static void on_wp_default(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    gtk_file_chooser_unselect_all(GTK_FILE_CHOOSER(A.wp_chooser));
    wp_update_preview();
}

static GtkWidget *tab_wallpaper(void) {
    A.wp_preview = gtk_image_new();
    gtk_widget_set_halign(A.wp_preview, GTK_ALIGN_START);
    GtkWidget *frame = gtk_frame_new(NULL);
    gtk_frame_set_shadow_type(GTK_FRAME(frame), GTK_SHADOW_IN);
    gtk_widget_set_halign(frame, GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(frame), A.wp_preview);

    A.wp_chooser = gtk_file_chooser_button_new(_("Choose a wallpaper"), GTK_FILE_CHOOSER_ACTION_OPEN);
    GtkFileFilter *ff = gtk_file_filter_new();
    gtk_file_filter_set_name(ff, _("Images"));
    gtk_file_filter_add_pixbuf_formats(ff);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(A.wp_chooser), ff);
    gtk_file_chooser_button_set_width_chars(GTK_FILE_CHOOSER_BUTTON(A.wp_chooser), 26);
    g_signal_connect(A.wp_chooser, "selection-changed", G_CALLBACK(on_wp_changed), NULL);

    GtkWidget *def = gtk_button_new_with_label(_("Use system default"));
    g_signal_connect(def, "clicked", G_CALLBACK(on_wp_default), NULL);
    GtkWidget *crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(crow), A.wp_chooser, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(crow), def, FALSE, FALSE, 0);
    gtk_widget_set_halign(crow, GTK_ALIGN_END);

    A.wp_mode = gtk_combo_box_text_new();
    for (const NedeWallMode *m = NEDE_WALL_MODES; m->id; m++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.wp_mode), m->id, _(m->label));
    g_signal_connect(A.wp_mode, "changed", G_CALLBACK(on_wp_changed), NULL);

    A.wp_color = gtk_color_button_new();
    gtk_color_button_set_title(GTK_COLOR_BUTTON(A.wp_color), _("Background color"));
    g_signal_connect(A.wp_color, "color-set", G_CALLBACK(on_wp_changed), NULL);

    GtkWidget *grid = new_grid();
    add_row(grid, 0, _("Image"), crow);
    add_row(grid, 1, _("Fit"), A.wp_mode);
    add_row(grid, 2, _("Background color"), A.wp_color);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Wallpaper")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), frame, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("The color shows around the image and when \"Solid color\" is chosen.")),
        FALSE, FALSE, 0);
    return tab_wrap(box);
}

/* ---- Panel ---- */

static GtkWidget *tab_panel(void) {
    GtkWidget *g1 = new_grid(), *g2 = new_grid(), *g3 = new_grid();

    A.pn_pos = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.pn_pos), "bottom", _("Bottom"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.pn_pos), "top", _("Top"));
    add_row(g1, 0, _("Panel position"), A.pn_pos);
    A.pn_height = gtk_spin_button_new_with_range(24, 64, 2);
    add_row(g1, 1, _("Panel height (px)"), A.pn_height);

    A.pn_24h = gtk_switch_new();
    add_row(g2, 0, _("24-hour clock"), A.pn_24h);
    A.pn_sec = gtk_switch_new();
    add_row(g2, 1, _("Show seconds"), A.pn_sec);
    A.pn_date = gtk_switch_new();
    add_row(g2, 2, _("Show date"), A.pn_date);

    A.pn_vol = gtk_switch_new();
    add_row(g3, 0, _("Volume"), A.pn_vol);
    A.pn_bat = gtk_switch_new();
    add_row(g3, 1, _("Battery"), A.pn_bat);
    A.pn_net = gtk_switch_new();
    add_row(g3, 2, _("Network"), A.pn_net);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Position and size")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Clock")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), g2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Indicators")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), g3, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("The panel restarts when you press Apply.")), FALSE, FALSE, 0);
    return tab_wrap(box);
}

/* ---- Desktop ---- */

static GtkWidget *tab_desktop(void) {
    GtkWidget *g1 = new_grid(), *g2 = new_grid();

    A.dk_icons = gtk_switch_new();
    add_row(g1, 0, _("Show icons from the Desktop folder"), A.dk_icons);
    A.dk_trash = gtk_switch_new();
    add_row(g1, 1, _("Show the Bin"), A.dk_trash);
    A.dk_labels = gtk_switch_new();
    add_row(g1, 2, _("Show icon names"), A.dk_labels);

    A.dk_size = gtk_spin_button_new_with_range(32, 128, 8);
    add_row(g2, 0, _("Icon size (px)"), A.dk_size);
    A.dk_cols = gtk_spin_button_new_with_range(1, 8, 1);
    add_row(g2, 1, _("Icons per row"), A.dk_cols);
    A.dk_color = gtk_color_button_new();
    gtk_color_button_set_title(GTK_COLOR_BUTTON(A.dk_color), _("Icon name color"));
    add_row(g2, 2, _("Icon name color"), A.dk_color);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Desktop icons")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Size and layout")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), g2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("The desktop restarts when you press Apply.")), FALSE, FALSE, 0);
    return tab_wrap(box);
}

/* ---- Terminal ---- */

static void on_term_open(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (!apply_all_hook()) return;
    char *argv[] = { (char *)"nedeterminal", NULL };
    GError *e = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e)) {
        set_status(_("Could not start nedeterminal."));
        g_clear_error(&e);
    }
}

static GtkWidget *tab_terminal(void) {
    GtkWidget *g1 = new_grid(), *g2 = new_grid();

    A.tm_font = gtk_font_button_new();
    gtk_font_chooser_set_filter_func(GTK_FONT_CHOOSER(A.tm_font), mono_filter, NULL, NULL);
    gtk_font_button_set_title(GTK_FONT_BUTTON(A.tm_font), _("Terminal font"));
    add_row(g1, 0, _("Font"), A.tm_font);

    A.tm_scheme = gtk_combo_box_text_new();
    for (const NedeTermScheme *sc = NEDE_TERM_SCHEMES; sc->id; sc++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.tm_scheme), sc->id, _(sc->label));
    add_row(g1, 1, _("Color scheme"), A.tm_scheme);

    A.tm_opacity = gtk_spin_button_new_with_range(30, 100, 5);
    add_row(g1, 2, _("Background opacity (%)"), A.tm_opacity);

    A.tm_cursor = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.tm_cursor), "block", _("Block"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.tm_cursor), "ibeam", _("Bar"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(A.tm_cursor), "underline", _("Underline"));
    add_row(g1, 3, _("Cursor shape"), A.tm_cursor);

    A.tm_blink = gtk_switch_new();
    add_row(g1, 4, _("Blinking cursor"), A.tm_blink);

    A.tm_scroll = gtk_spin_button_new_with_range(0, 100000, 1000);
    add_row(g2, 0, _("Scrollback (lines)"), A.tm_scroll);

    A.tm_shell = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(A.tm_shell), "$SHELL");
    gtk_entry_set_width_chars(GTK_ENTRY(A.tm_shell), 18);
    add_row(g2, 1, _("Shell"), A.tm_shell);

    A.tm_confirm = gtk_switch_new();
    add_row(g2, 2, _("Ask before closing a window with several tabs"), A.tm_confirm);

    GtkWidget *open = gtk_button_new_with_label(_("Open terminal"));
    gtk_widget_set_halign(open, GTK_ALIGN_START);
    g_signal_connect(open, "clicked", G_CALLBACK(on_term_open), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Look")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Behavior")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), g2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), open, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Open terminals follow these settings right after you press Apply. "
                     "The shell is used for new tabs.")), FALSE, FALSE, 0);
    return tab_wrap(box);
}

static GtkWidget *page_appearance(void) {
    GtkWidget *page = tabbed_page(_("Appearance and personalization"), &A.app_stack);
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_theme(),     "theme",     _("Theme"));
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_windows(),   "windows",   _("Windows"));
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_wallpaper(), "wallpaper", _("Wallpaper"));
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_panel(),     "panel",     _("Panel"));
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_desktop(),   "desktop",   _("Desktop"));
    gtk_stack_add_titled(GTK_STACK(A.app_stack), tab_terminal(),  "terminal",  _("Terminal"));
    return page;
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

/* ---------------------------------------------------------------- */
/*  About: system name + logo                                        */
/* ---------------------------------------------------------------- */

/* Value of KEY from /etc/os-release (or /usr/lib/os-release), unquoted. */
static char *os_release_get(const char *key) {
    static const char *files[] = { "/etc/os-release", "/usr/lib/os-release", NULL };
    gsize kl = strlen(key);
    for (int f = 0; files[f]; f++) {
        char *c = NULL;
        if (!g_file_get_contents(files[f], &c, NULL, NULL)) continue;
        char **lines = g_strsplit(c, "\n", -1);
        char *val = NULL;
        for (int i = 0; lines[i] && !val; i++) {
            if (strncmp(lines[i], key, kl) != 0 || lines[i][kl] != '=') continue;
            char *v = g_strstrip(g_strdup(lines[i] + kl + 1));
            gsize n = strlen(v);
            if (n >= 2 && (v[0] == '"' || v[0] == '\'') && v[n - 1] == v[0]) {
                v[n - 1] = '\0';
                char *u = g_strcompress(v + 1);       /* \" \$ \\ \` */
                g_free(v);
                v = u;
            }
            val = v;
        }
        g_strfreev(lines);
        g_free(c);
        if (val) return val;
    }
    return NULL;
}

static char *system_name(void) {
    char *n = os_release_get("PRETTY_NAME");
    if (n && *n) return n;
    g_free(n);
    n = os_release_get("NAME");
    char *v = os_release_get("VERSION");
    if (n && *n) {
        char *r = (v && *v) ? g_strdup_printf("%s %s", n, v) : g_strdup(n);
        g_free(n); g_free(v);
        return r;
    }
    g_free(n); g_free(v);
    struct utsname u;
    return uname(&u) == 0 ? g_strdup(u.sysname) : g_strdup("Linux");
}

/* How well a /usr/share/pixmaps file looks like the logo of this OS.
 * Returns < 0 if it is not a logo candidate at all. */
static int logo_score(const char *file, const char *id, char **like, const char *logo_key) {
    char *lower = g_ascii_strdown(file, -1);
    const char *exts[] = { ".svg", ".svgz", ".png", ".xpm", ".jpg", ".jpeg", NULL };
    const char *ext = NULL;
    for (int i = 0; exts[i]; i++)
        if (g_str_has_suffix(lower, exts[i])) { ext = exts[i]; break; }
    int score = -1;

    if (ext && !strstr(lower, "symbolic")) {
        char *stem = g_strndup(lower, strlen(lower) - strlen(ext));
        gboolean by_id   = id && *id && g_str_has_prefix(stem, id);
        gboolean by_key  = logo_key && *logo_key && g_strcmp0(stem, logo_key) == 0;
        gboolean by_like = FALSE;
        for (int i = 0; like && like[i]; i++)
            if (*like[i] && g_str_has_prefix(stem, like[i])) by_like = TRUE;
        gboolean generic = strstr(stem, "logo") || strstr(stem, "distributor");

        if (by_key || generic || (by_id && strcmp(stem, id) == 0)) {
            score = 1;
            if (by_key)  score += 60;
            if (by_id)   score += 100;
            else if (by_like) score += 40;
            if (!strcmp(ext, ".svg") || !strcmp(ext, ".svgz")) score += 10;
            else if (!strcmp(ext, ".png")) score += 5;
            /* variants meant for dark/light backgrounds, wordmarks, tiny sizes */
            const char *bad[] = { "text", "dark", "white", "mono", "banner", "splash", "small", "watermark", NULL };
            for (int i = 0; bad[i]; i++) if (strstr(stem, bad[i])) score -= 30;
        }
        g_free(stem);
    }
    g_free(lower);
    return score;
}

/* Path of the OS logo in /usr/share/pixmaps, or NULL. */
static char *find_pixmaps_logo(void) {
    const char *dirpath = "/usr/share/pixmaps";
    GDir *dir = g_dir_open(dirpath, 0, NULL);
    if (!dir) return NULL;

    char *id = os_release_get("ID");
    char *like_s = os_release_get("ID_LIKE");
    char *logo_key = os_release_get("LOGO");
    if (id) { char *l = g_ascii_strdown(id, -1); g_free(id); id = l; }
    char **like = g_strsplit(like_s ? like_s : "", " ", -1);
    for (int i = 0; like[i]; i++) { char *l = g_ascii_strdown(like[i], -1); g_free(like[i]); like[i] = l; }
    if (logo_key) { char *l = g_ascii_strdown(logo_key, -1); g_free(logo_key); logo_key = l; }

    char *best = NULL;
    int best_score = 0;
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        int sc = logo_score(name, id, like, logo_key);
        if (sc < 0) continue;
        char *path = g_build_filename(dirpath, name, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) { g_free(path); continue; }
        int w = 0;
        if (gdk_pixbuf_get_file_info(path, &w, NULL) == NULL) { g_free(path); continue; }  /* not an image we can load */
        sc += CLAMP(w / 64, 0, 8);                                   /* prefer bigger bitmaps */
        if (sc > best_score || (sc == best_score && best && strcmp(path, best) < 0)) {
            g_free(best);
            best = path;
            best_score = sc;
        } else {
            g_free(path);
        }
    }
    g_dir_close(dir);
    g_free(id); g_free(like_s); g_free(logo_key);
    g_strfreev(like);
    return best;
}

static void about_set_logo(GtkWidget *image) {
    const int SZ = 128;
    int scale = gtk_widget_get_scale_factor(image);
    GdkPixbuf *pb = NULL;

    char *path = find_pixmaps_logo();                    /* 1. /usr/share/pixmaps */
    if (path) {
        pb = gdk_pixbuf_new_from_file_at_scale(path, SZ * scale, SZ * scale, TRUE, NULL);
        g_free(path);
    }
    if (!pb) {                                           /* 2. icon theme: LOGO= from os-release, then generic */
        GtkIconTheme *th = gtk_icon_theme_get_default();
        char *key = os_release_get("LOGO");
        const char *names[] = { key, "distributor-logo", "start-here", NULL };
        for (int i = 0; names[i] && !pb; i++) {
            if (!names[i] || !*names[i] || !gtk_icon_theme_has_icon(th, names[i])) continue;
            pb = gtk_icon_theme_load_icon_for_scale(th, names[i], SZ, scale, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
        }
        g_free(key);
    }
    if (pb) {
        cairo_surface_t *surf = gdk_cairo_surface_create_from_pixbuf(pb, scale, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(image), surf);
        cairo_surface_destroy(surf);
        g_object_unref(pb);
    } else {
        gtk_widget_set_no_show_all(image, TRUE);
        gtk_widget_hide(image);
    }
}

static GtkWidget *page_about(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);

    GtkWidget *h = gtk_label_new(NULL);
    char *m = g_markup_printf_escaped("<span size='x-large' weight='bold'>%s</span>", _("About"));
    gtk_label_set_markup(GTK_LABEL(h), m);
    g_free(m);
    gtk_widget_set_halign(h, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);

    /* logo + system name */
    GtkWidget *logo = gtk_image_new();
    gtk_widget_set_halign(logo, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), logo, FALSE, FALSE, 12);
    about_set_logo(logo);

    char *sys = system_name();
    GtkWidget *name = gtk_label_new(NULL);
    char *nm = g_markup_printf_escaped("<span size='xx-large' weight='bold'>%s</span>", sys);
    gtk_label_set_markup(GTK_LABEL(name), nm);
    gtk_label_set_selectable(GTK_LABEL(name), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(name), TRUE);
    gtk_label_set_justify(GTK_LABEL(name), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(name, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), name, FALSE, FALSE, 0);
    g_free(nm);
    g_free(sys);

    /* details */
    struct utsname u;
    gboolean have_u = uname(&u) == 0;
    GtkWidget *grid = new_grid();
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
    int r = 0;
    struct { const char *k; char *v; } rows[] = {
        { _("NeDE version"), g_strdup(NEDE_VERSION) },
        { _("Kernel"),       have_u ? g_strdup_printf("%s %s", u.sysname, u.release) : g_strdup("-") },
        { _("Architecture"), have_u ? g_strdup(u.machine) : g_strdup("-") },
        { _("Device name"),  g_strdup(g_get_host_name()) },
    };
    for (int i = 0; i < N_ELEMS(rows); i++) {
        GtkWidget *k = gtk_label_new(rows[i].k);
        gtk_style_context_add_class(gtk_widget_get_style_context(k), "dim-label");
        gtk_widget_set_halign(k, GTK_ALIGN_END);
        GtkWidget *v = gtk_label_new(rows[i].v);
        gtk_label_set_selectable(GTK_LABEL(v), TRUE);
        gtk_widget_set_halign(v, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(grid), k, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), v, 1, r, 1, 1);
        r++;
        g_free(rows[i].v);
    }
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 10);

    /* config paths (kept from earlier versions) */
    char *cdir = compositor_dir();
    char *cfg = nede_config_file();
    char *info = g_strdup_printf(_("Compositor config: %s\nNeDE config: %s"), cdir, cfg);
    GtkWidget *paths = note_label(info);
    gtk_label_set_selectable(GTK_LABEL(paths), TRUE);
    gtk_label_set_justify(GTK_LABEL(paths), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(paths, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), paths, FALSE, FALSE, 0);
    g_free(info); g_free(cdir); g_free(cfg);

    /* big wordmark at the bottom */
    GtkWidget *mark = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(mark), "<span size='40960' weight='bold'>NeDE ■●▲★</span>");
    gtk_widget_set_halign(mark, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(mark, GTK_ALIGN_END);
    gtk_widget_set_vexpand(mark, TRUE);
    gtk_widget_set_margin_bottom(mark, 10);
    gtk_box_pack_end(GTK_BOX(box), mark, TRUE, TRUE, 0);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(sw), box);
    return sw;
}

/* ---------------------------------------------------------------- */
/*  Security (placeholder)                                           */
/* ---------------------------------------------------------------- */

static GtkWidget *page_security(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("Login settings for ReltenDM will appear here in a future version.")),
        FALSE, FALSE, 0);
    return make_page(_("Login (ReltenDM)"), box);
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
    char **env = g_environ_setenv(g_get_environ(), "LC_ALL", "C", TRUE);   /* parseable output */
    gboolean ok = g_spawn_sync(NULL, (char **)argv, env, fl, NULL, NULL, out, NULL, &status, &e);
    g_strfreev(env);
    if (!ok) {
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

/* Runs a fixed shell snippet in a terminal emulator so the user sees what
 * it does and can enter the sudo password. Inside the snippet $1 is `arg`
 * and $2 is the "press Enter" prompt. Our own nedeterminal comes first. */
static gboolean run_in_terminal(const char *script, const char *arg) {
    static const struct { const char *bin; const char *flag; } TERMS[] = {
        { "nedeterminal", "-e" }, { "foot", NULL }, { "kitty", NULL }, { "alacritty", "-e" },
        { "xfce4-terminal", "-x" }, { "gnome-terminal", "--" }, { "konsole", "-e" },
        { "xterm", "-e" }, { "x-terminal-emulator", "-e" },
    };
    for (int i = 0; i < N_ELEMS(TERMS); i++) {
        if (!have_program(TERMS[i].bin)) continue;
        GPtrArray *a = g_ptr_array_new();
        g_ptr_array_add(a, (gpointer)TERMS[i].bin);
        if (TERMS[i].flag) g_ptr_array_add(a, (gpointer)TERMS[i].flag);
        g_ptr_array_add(a, (gpointer)"bash");
        g_ptr_array_add(a, (gpointer)"-c");
        g_ptr_array_add(a, (gpointer)script);
        g_ptr_array_add(a, (gpointer)"nede-update");
        g_ptr_array_add(a, (gpointer)arg);
        g_ptr_array_add(a, (gpointer)_("Press Enter to close this window"));
        g_ptr_array_add(a, NULL);
        gboolean ok = g_spawn_async(NULL, (char **)a->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
        g_ptr_array_free(a, TRUE);
        if (ok) return TRUE;
    }
    return FALSE;
}

/* Runs <dir>/install.sh of a downloaded release. */
static gboolean launch_in_terminal(const char *dir) {
    return run_in_terminal("cd \"$1\" || exit 1; bash ./install.sh; st=$?; echo; read -r -p \"$2\" _; exit $st", dir);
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

static GtkWidget *tab_updates_nede(void) {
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
    return tab_wrap(box);
}

/* ---- operating system packages ---- */

typedef struct { const char *bin, *name, *install; } PmDef;

/* `install` is a fixed command line, run in a terminal where sudo asks for the password */
static const PmDef PMS[] = {
    { "apt-get", "APT",    "sudo apt update && sudo apt upgrade" },
    { "dnf",     "DNF",    "sudo dnf upgrade" },
    { "pacman",  "pacman", "sudo pacman -Syu" },
    { "zypper",  "zypper", "sudo zypper refresh && sudo zypper update" },
    { "apk",     "apk",    "sudo apk update && sudo apk upgrade" },
};

static const PmDef *find_pm(void) {
    for (int i = 0; i < N_ELEMS(PMS); i++)
        if (have_program(PMS[i].bin)) return &PMS[i];
    return NULL;
}

typedef struct { int count; char *text; char *err; } SysResult;

static void sys_result_free(gpointer p) {
    SysResult *r = p;
    g_free(r->text); g_free(r->err); g_free(r);
}

static void sys_add(GString *t, const char *name, const char *ver) {
    if (t->len > 64 * 1024) return;                    /* keep the list view light */
    g_string_append_printf(t, "%s  %s\n", name, ver && *ver ? ver : "");
}

/* Lists pending updates without root, from the package lists the system
 * already has (they are refreshed when the update itself is run). */
static void sys_check_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)data; (void)c;
    const PmDef *pm = find_pm();
    SysResult *res = g_new0(SysResult, 1);
    GString *txt = g_string_new(NULL);
    char *out = NULL;
    int rc = 0;

    if (!pm) {
        res->err = g_strdup(_("No supported package manager was found."));
    } else if (!strcmp(pm->bin, "apt-get")) {
        const char *argv[] = { "apt", "list", "--upgradable", NULL };
        rc = run_cmd(argv, &out);
        if (rc != 0 || !out) res->err = g_strdup(_("Could not read the list of updates."));
        else {
            char **ln = g_strsplit(out, "\n", -1);
            for (int i = 0; ln[i]; i++) {
                char *slash = strchr(ln[i], '/');
                if (!slash) continue;                      /* "Listing..." header */
                char **tok = g_strsplit(slash, " ", 3);
                *slash = '\0';
                sys_add(txt, ln[i], tok[0] && tok[1] ? tok[1] : "");
                res->count++;
                g_strfreev(tok);
            }
            g_strfreev(ln);
        }
    } else if (!strcmp(pm->bin, "dnf")) {
        const char *argv[] = { "dnf", "-q", "check-update", NULL };
        rc = run_cmd(argv, &out);
        if (rc != 0 && rc != 100) res->err = g_strdup(_("Could not read the list of updates."));
        else if (rc == 100 && out) {
            char **ln = g_strsplit(out, "\n", -1);
            for (int i = 0; ln[i]; i++) {
                if (g_str_has_prefix(ln[i], "Obsoleting")) break;
                char **tok = g_strsplit_set(ln[i], " \t", -1);
                char *f[3] = { NULL, NULL, NULL };
                int n = 0;
                for (int j = 0; tok[j] && n < 3; j++) if (*tok[j]) f[n++] = tok[j];
                if (n >= 3 && strchr(f[0], '.')) { sys_add(txt, f[0], f[1]); res->count++; }
                g_strfreev(tok);
            }
            g_strfreev(ln);
        }
    } else if (!strcmp(pm->bin, "pacman")) {
        gboolean cu = have_program("checkupdates");     /* pacman-contrib: fresh copy of the sync db */
        const char *a1[] = { "checkupdates", NULL }, *a2[] = { "pacman", "-Qu", NULL };
        rc = run_cmd(cu ? a1 : a2, &out);
        gboolean has = (rc == 0);
        if (!has && rc != (cu ? 2 : 1)) res->err = g_strdup(_("Could not read the list of updates."));
        else if (has && out) {
            char **ln = g_strsplit(out, "\n", -1);
            for (int i = 0; ln[i]; i++) {                /* "name old -> new" */
                char **tok = g_strsplit(ln[i], " ", -1);
                guint n = g_strv_length(tok);
                if (n >= 4) { sys_add(txt, tok[0], tok[n - 1]); res->count++; }
                g_strfreev(tok);
            }
            g_strfreev(ln);
        }
    } else if (!strcmp(pm->bin, "zypper")) {
        const char *argv[] = { "zypper", "-q", "--non-interactive", "list-updates", NULL };
        rc = run_cmd(argv, &out);
        if (rc != 0 || !out) res->err = g_strdup(_("Could not read the list of updates."));
        else {
            char **ln = g_strsplit(out, "\n", -1);
            for (int i = 0; ln[i]; i++) {
                if (!g_str_has_prefix(ln[i], "v |")) continue;
                char **col = g_strsplit(ln[i], "|", -1);
                if (g_strv_length(col) >= 5) {
                    sys_add(txt, g_strstrip(col[2]), g_strstrip(col[4]));
                    res->count++;
                }
                g_strfreev(col);
            }
            g_strfreev(ln);
        }
    } else {                                              /* apk */
        const char *argv[] = { "apk", "list", "-u", NULL };
        rc = run_cmd(argv, &out);
        if (rc != 0 || !out) res->err = g_strdup(_("Could not read the list of updates."));
        else {
            char **ln = g_strsplit(out, "\n", -1);
            for (int i = 0; ln[i]; i++) {
                if (!strstr(ln[i], "upgradable")) continue;
                char *sp = strchr(ln[i], ' ');
                if (sp) *sp = '\0';
                sys_add(txt, ln[i], "");
                res->count++;
            }
            g_strfreev(ln);
        }
    }
    g_free(out);
    res->text = g_string_free(txt, FALSE);
    g_task_return_pointer(task, res, sys_result_free);
}

static void sys_set_busy(gboolean busy) {
    A.sys_busy = busy;
    gtk_widget_set_sensitive(A.sys_check, !busy);
    gtk_widget_set_sensitive(A.sys_install, !busy && find_pm() != NULL);
    if (busy) gtk_spinner_start(GTK_SPINNER(A.sys_spin));
    else      gtk_spinner_stop(GTK_SPINNER(A.sys_spin));
    gtk_widget_set_visible(A.sys_spin, busy);
}

static void sys_check_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src; (void)user;
    SysResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(A.sys_notes));
    if (r && r->err) {
        gtk_label_set_text(GTK_LABEL(A.sys_status), r->err);
        gtk_text_buffer_set_text(buf, "", -1);
    } else if (r) {
        char *m = r->count == 0 ? g_strdup(_("The system is up to date."))
                                : g_strdup_printf(_("%d updates are available."), r->count);
        gtk_label_set_text(GTK_LABEL(A.sys_status), m);
        g_free(m);
        gtk_text_buffer_set_text(buf, r->text ? r->text : "", -1);
    }
    sys_result_free(r);
    sys_set_busy(FALSE);
}

static void on_sys_check(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (A.sys_busy) return;
    sys_set_busy(TRUE);
    gtk_label_set_text(GTK_LABEL(A.sys_status), _("Checking for updates…"));
    GTask *t = g_task_new(NULL, NULL, sys_check_done, NULL);
    g_task_run_in_thread(t, sys_check_thread);
    g_object_unref(t);
}

static void on_sys_install(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    const PmDef *pm = find_pm();
    if (!pm) return;

    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(A.win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                            GTK_BUTTONS_NONE, _("Update the system?"));
    char *m = g_strdup_printf(_("The command below runs in a terminal window and asks for your "
                                "password (sudo):\n\n%s"), pm->install);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", m);
    g_free(m);
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Cancel"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(dlg), _("Update"), GTK_RESPONSE_OK);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_CANCEL);
    gboolean go = gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(dlg);
    if (!go) return;

    if (run_in_terminal("eval \"$1\"; st=$?; echo; read -r -p \"$2\" _; exit $st", pm->install)) {
        gtk_label_set_text(GTK_LABEL(A.sys_status), _("The update is running in a terminal window."));
    } else {
        char *msg = g_strdup_printf(_("No terminal emulator found. Run this in a terminal:\n%s"), pm->install);
        gtk_label_set_text(GTK_LABEL(A.sys_status), msg);
        g_free(msg);
    }
}

static GtkWidget *tab_updates_system(void) {
    const PmDef *pm = find_pm();
    GtkWidget *grid = new_grid();
    GtkWidget *pml = gtk_label_new(pm ? pm->name : _("not found"));
    gtk_label_set_selectable(GTK_LABEL(pml), TRUE);
    add_row(grid, 0, _("Package manager"), pml);

    A.sys_check = gtk_button_new_with_label(_("Check for updates"));
    g_signal_connect(A.sys_check, "clicked", G_CALLBACK(on_sys_check), NULL);
    A.sys_spin = gtk_spinner_new();
    gtk_widget_set_no_show_all(A.sys_spin, TRUE);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(row), A.sys_check, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), A.sys_spin, FALSE, FALSE, 0);

    A.sys_status = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(A.sys_status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(A.sys_status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(A.sys_status), 0.0f);

    A.sys_notes = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(A.sys_notes), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(A.sys_notes), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(A.sys_notes), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(A.sys_notes), 8);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sw), GTK_SHADOW_IN);
    gtk_widget_set_size_request(sw, -1, 170);
    gtk_container_add(GTK_CONTAINER(sw), A.sys_notes);

    A.sys_install = gtk_button_new_with_label(_("Update system"));
    gtk_style_context_add_class(gtk_widget_get_style_context(A.sys_install), "suggested-action");
    gtk_widget_set_sensitive(A.sys_install, pm != NULL);
    gtk_widget_set_halign(A.sys_install, GTK_ALIGN_START);
    g_signal_connect(A.sys_install, "clicked", G_CALLBACK(on_sys_install), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.sys_status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Available updates")), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), A.sys_install, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("The list comes from the package lists your system already has. "
                     "They are refreshed when you update.")), FALSE, FALSE, 0);
    return tab_wrap(box);
}

static GtkWidget *page_updates(void) {
    GtkWidget *page = tabbed_page(_("NeDE and System"), &A.upd_stack);
    gtk_stack_add_titled(GTK_STACK(A.upd_stack), tab_updates_nede(),   "nede",   "NeDE");
    gtk_stack_add_titled(GTK_STACK(A.upd_stack), tab_updates_system(), "system", _("System"));
    return page;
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

/* ---- panel / desktop / terminal / wallpaper: struct <-> widgets ---- */

static void panel_to_ui(const NedePanelConfig *c) {
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.pn_pos), c->position);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.pn_height), c->height);
    gtk_switch_set_active(GTK_SWITCH(A.pn_24h), c->clock_24h);
    gtk_switch_set_active(GTK_SWITCH(A.pn_sec), c->clock_seconds);
    gtk_switch_set_active(GTK_SWITCH(A.pn_date), c->clock_date);
    gtk_switch_set_active(GTK_SWITCH(A.pn_vol), c->show_volume);
    gtk_switch_set_active(GTK_SWITCH(A.pn_bat), c->show_battery);
    gtk_switch_set_active(GTK_SWITCH(A.pn_net), c->show_network);
}

static void panel_from_ui(NedePanelConfig *c) {
    const char *pos = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.pn_pos));
    c->position = g_strdup(pos ? pos : "bottom");
    c->height = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.pn_height));
    c->clock_24h = gtk_switch_get_active(GTK_SWITCH(A.pn_24h));
    c->clock_seconds = gtk_switch_get_active(GTK_SWITCH(A.pn_sec));
    c->clock_date = gtk_switch_get_active(GTK_SWITCH(A.pn_date));
    c->show_volume = gtk_switch_get_active(GTK_SWITCH(A.pn_vol));
    c->show_battery = gtk_switch_get_active(GTK_SWITCH(A.pn_bat));
    c->show_network = gtk_switch_get_active(GTK_SWITCH(A.pn_net));
}

static gboolean panel_differs(const NedePanelConfig *a, const NedePanelConfig *b) {
    return g_strcmp0(a->position, b->position) || a->height != b->height ||
           a->clock_24h != b->clock_24h || a->clock_seconds != b->clock_seconds ||
           a->clock_date != b->clock_date || a->show_volume != b->show_volume ||
           a->show_battery != b->show_battery || a->show_network != b->show_network;
}

static void desktop_to_ui(const NedeDesktopConfig *c) {
    gtk_switch_set_active(GTK_SWITCH(A.dk_icons), c->show_icons);
    gtk_switch_set_active(GTK_SWITCH(A.dk_trash), c->show_trash);
    gtk_switch_set_active(GTK_SWITCH(A.dk_labels), c->show_labels);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.dk_size), c->icon_size);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.dk_cols), c->columns);
    color_set(A.dk_color, c->label_color);
}

static void wallpaper_to_ui(const NedeDesktopConfig *c) {
    if (c->wallpaper && *c->wallpaper && g_file_test(c->wallpaper, G_FILE_TEST_IS_REGULAR))
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(A.wp_chooser), c->wallpaper);
    else
        gtk_file_chooser_unselect_all(GTK_FILE_CHOOSER(A.wp_chooser));
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.wp_mode), c->wallpaper_mode);
    color_set(A.wp_color, c->wallpaper_color);
    wp_update_preview();
}

static void desktop_from_ui(NedeDesktopConfig *c) {
    c->show_icons = gtk_switch_get_active(GTK_SWITCH(A.dk_icons));
    c->show_trash = gtk_switch_get_active(GTK_SWITCH(A.dk_trash));
    c->show_labels = gtk_switch_get_active(GTK_SWITCH(A.dk_labels));
    c->icon_size = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.dk_size));
    c->columns = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.dk_cols));
    c->label_color = color_get(A.dk_color);

    char *wp = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(A.wp_chooser));
    c->wallpaper = wp ? wp : g_strdup("");
    const char *mode = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.wp_mode));
    c->wallpaper_mode = g_strdup(mode ? mode : "fill");
    c->wallpaper_color = color_get(A.wp_color);
}

static gboolean desktop_layout_differs(const NedeDesktopConfig *a, const NedeDesktopConfig *b) {
    return a->show_icons != b->show_icons || a->show_trash != b->show_trash ||
           a->show_labels != b->show_labels || a->icon_size != b->icon_size ||
           a->columns != b->columns || g_ascii_strcasecmp(a->label_color, b->label_color);
}

static gboolean wallpaper_differs(const NedeDesktopConfig *a, const NedeDesktopConfig *b) {
    return g_strcmp0(a->wallpaper, b->wallpaper) || g_strcmp0(a->wallpaper_mode, b->wallpaper_mode) ||
           g_ascii_strcasecmp(a->wallpaper_color, b->wallpaper_color);
}

static void terminal_to_ui(const NedeTermConfig *c) {
    gtk_font_chooser_set_font(GTK_FONT_CHOOSER(A.tm_font), c->font);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.tm_scheme), c->scheme);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.tm_opacity), c->opacity);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.tm_cursor), c->cursor_shape);
    gtk_switch_set_active(GTK_SWITCH(A.tm_blink), c->cursor_blink);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.tm_scroll), c->scrollback);
    gtk_entry_set_text(GTK_ENTRY(A.tm_shell), c->shell);
    gtk_switch_set_active(GTK_SWITCH(A.tm_confirm), c->confirm_close);
}

static void terminal_from_ui(NedeTermConfig *c) {
    char *f = gtk_font_chooser_get_font(GTK_FONT_CHOOSER(A.tm_font));
    c->font = f ? f : g_strdup("Monospace 11");
    const char *sc = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.tm_scheme));
    c->scheme = g_strdup(sc ? sc : "nede-dark");
    c->opacity = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.tm_opacity));
    const char *cs = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.tm_cursor));
    c->cursor_shape = g_strdup(cs ? cs : "block");
    c->cursor_blink = gtk_switch_get_active(GTK_SWITCH(A.tm_blink));
    c->scrollback = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(A.tm_scroll));
    c->shell = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(A.tm_shell))));
    c->confirm_close = gtk_switch_get_active(GTK_SWITCH(A.tm_confirm));
}

static void ui_load_extra(GKeyFile *kf) {
    NedePanelConfig pc = {0};
    nede_panel_config_load(kf, &pc);
    panel_to_ui(&pc);
    nede_panel_config_clear(&pc);

    NedeDesktopConfig dc = {0};
    nede_desktop_config_load(kf, &dc);
    desktop_to_ui(&dc);
    wallpaper_to_ui(&dc);
    nede_desktop_config_clear(&dc);

    NedeTermConfig tc = {0};
    nede_term_config_load(kf, &tc);
    terminal_to_ui(&tc);
    nede_term_config_clear(&tc);
}

/* ---- restarting what changed ---- */

static gboolean proc_running(const char *name) {
    const char *argv[] = { "pgrep", "-x", name, NULL };
    return run_cmd(argv, NULL) == 0;
}

/* Only if it is running: Settings must not start a panel inside another desktop. */
static void restart_program(const char *name) {
    if (!proc_running(name)) return;
    const char *kill_cmd[] = { "pkill", "-x", name, NULL };
    run_cmd(kill_cmd, NULL);
    for (int i = 0; i < 20 && proc_running(name); i++) g_usleep(50 * 1000);
    char *argv[] = { (char *)name, NULL };
    g_spawn_async(NULL, argv, NULL,
                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

static void apply_wallpaper_now(void) {
    if (!have_program("nede-wallpaper")) return;
    char *argv[] = { (char *)"nede-wallpaper", NULL };
    g_spawn_async(NULL, argv, NULL,
                  G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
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

    char *anim = nede_lf_get(env, "NECO_ANIMATIONS", '=');
    gtk_switch_set_active(GTK_SWITCH(A.anim_switch), !env_value_is_off(anim));
    gtk_widget_set_sensitive(A.anim_switch, using_necompositor());
    g_free(anim);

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

    ui_load_extra(kf);

    A.loading = TRUE;
    A.auto_check = nede_cfg_bool(kf, "Updates", "auto_check", FALSE);
    gtk_switch_set_active(GTK_SWITCH(A.upd_auto), A.auto_check);
    A.loading = FALSE;

    /* theme tab: scheme (nede.conf), GTK theme (settings.ini), window theme (rc.xml) */
    A.th_loading = TRUE;
    char *scheme = nede_cfg_str(kf, "Appearance", "scheme", "");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.th_scheme),
        (!g_strcmp0(scheme, "light") || !g_strcmp0(scheme, "dark")) ? scheme : "__keep");
    g_free(scheme);
    char *gtk_theme = nede_gtk_theme_get();
    theme_combo_select(A.th_gtk, gtk_theme);
    g_free(gtk_theme);
    char *rc_path = compositor_file("rc.xml"), *rc_xml = NULL, *wm_theme = NULL;
    if (g_file_get_contents(rc_path, &rc_xml, NULL, NULL)) {
        wm_theme = nede_rcxml_theme_get(rc_xml);
        g_free(rc_xml);
    }
    g_free(rc_path);
    theme_combo_select(A.th_wm, wm_theme);
    free(wm_theme);
    A.th_loading = FALSE;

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

    /* animations: only NECO_ANIMATIONS=off is written, "on" is the default (NECO_ANIMATION_MS is left alone) */
    if (using_necompositor()) {
        if (gtk_switch_get_active(GTK_SWITCH(A.anim_switch))) nede_lf_unset(env, "NECO_ANIMATIONS", '=');
        else                                                   nede_lf_set(env, "NECO_ANIMATIONS", '=', "off");
    }

    gboolean ok = nede_lf_save(env);
    nede_lf_free(env);
    g_free(layout);
    return ok;
}

typedef struct { gboolean panel, desktop, wallpaper, gtk; } Changed;

/* Window theme -> <theme><name> in the compositor's rc.xml */
static gboolean apply_wm_theme(void) {
    const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.th_wm));
    if (!id) return TRUE;
    char *rc = compositor_file("rc.xml"), *xml = NULL;
    if (!g_file_get_contents(rc, &xml, NULL, NULL)) { g_free(rc); return TRUE; }   /* nothing to edit */
    char *nx = nede_rcxml_theme_set(xml, g_strcmp0(id, THEME_DEFAULT) ? id : NULL);
    gboolean ok = nx != NULL;
    if (nx && strcmp(nx, xml) != 0) ok = g_file_set_contents(rc, nx, -1, NULL);
    free(nx);
    g_free(xml);
    g_free(rc);
    return ok;
}

/* GTK applications read gsettings first on Wayland, settings.ini otherwise: set both.
 * `timeout` guards against a gsettings that waits for a missing D-Bus. */
static void sync_gsettings(gboolean theme_changed, const char *theme, int dark) {
    if (!have_program("gsettings")) return;
    if (theme_changed) {
        if (theme && *theme) {
            const char *a[] = { "timeout", "5", "gsettings", "set", "org.gnome.desktop.interface", "gtk-theme", theme, NULL };
            run_cmd(a, NULL);
        } else {
            const char *a[] = { "timeout", "5", "gsettings", "reset", "org.gnome.desktop.interface", "gtk-theme", NULL };
            run_cmd(a, NULL);
        }
    }
    if (dark >= 0) {
        const char *a[] = { "timeout", "5", "gsettings", "set", "org.gnome.desktop.interface", "color-scheme",
                            dark ? "prefer-dark" : "default", NULL };
        run_cmd(a, NULL);
    }
}

/* GTK theme + dark flag -> ~/.config/gtk-{3,4}.0/settings.ini (and gsettings) */
static gboolean apply_gtk_theme(Changed *ch) {
    const char *th  = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.th_gtk));
    const char *sch = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.th_scheme));
    if (!th || !sch) return TRUE;
    const char *want = g_strcmp0(th, THEME_DEFAULT) ? th : NULL;
    int dark = !g_strcmp0(sch, "dark") ? 1 : !g_strcmp0(sch, "light") ? 0 : -1;   /* -1: leave as is */

    char *cur = nede_gtk_theme_get();
    gboolean theme_changed = g_strcmp0(want, cur) != 0;
    gboolean dark_changed  = dark >= 0 && dark != (nede_gtk_dark_get() > 0 ? 1 : 0);
    g_free(cur);
    if (!theme_changed && !dark_changed) return TRUE;

    gboolean ok = nede_gtk_settings_store(want, dark_changed ? dark : -1);
    sync_gsettings(theme_changed, want, dark_changed ? dark : -1);
    if (ok) ch->gtk = TRUE;
    return ok;
}

static gboolean apply_nede_conf(char **new_lang, Changed *ch) {
    GKeyFile *kf = nede_config_load();

    /* what is stored now vs. what the widgets say -> restart only what changed */
    NedePanelConfig op = {0}, np = {0};
    NedeDesktopConfig od = {0}, nd = {0};
    NedeTermConfig nt = {0};
    nede_panel_config_load(kf, &op);
    nede_desktop_config_load(kf, &od);
    panel_from_ui(&np);
    desktop_from_ui(&nd);
    terminal_from_ui(&nt);
    ch->panel = panel_differs(&op, &np);
    ch->desktop = desktop_layout_differs(&od, &nd);
    ch->wallpaper = wallpaper_differs(&od, &nd);
    nede_panel_config_store(kf, &np);
    nede_desktop_config_store(kf, &nd);
    nede_term_config_store(kf, &nt);
    nede_panel_config_clear(&op); nede_panel_config_clear(&np);
    nede_desktop_config_clear(&od); nede_desktop_config_clear(&nd);
    nede_term_config_clear(&nt);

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

    /* colour scheme: the launcher reads it; "Custom (unchanged)" leaves what is stored */
    const char *scheme = gtk_combo_box_get_active_id(GTK_COMBO_BOX(A.th_scheme));
    if (scheme && g_strcmp0(scheme, "__keep") != 0)
        g_key_file_set_string(kf, "Appearance", "scheme", scheme);

    gboolean ok = nede_config_save(kf);
    g_key_file_free(kf);
    return ok;
}

static void restart_self(void) {
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(A.stack));
    char *arg = g_strdup_printf("--page=%s", page ? page : "language");
    const char *tab = !g_strcmp0(page, "appearance") ? gtk_stack_get_visible_child_name(GTK_STACK(A.app_stack))
                    : !g_strcmp0(page, "updates")    ? gtk_stack_get_visible_child_name(GTK_STACK(A.upd_stack))
                    : NULL;
    char *targ = tab ? g_strdup_printf("--tab=%s", tab) : NULL;
    char *argv[] = { exe ? exe : (char *)"nedesettings", arg, targ, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    g_free(targ);
    g_free(arg);
    g_free(exe);
    gtk_main_quit();
}

static gboolean apply_all(gboolean allow_restart) {
    char *lang = NULL;
    Changed ch = {0};
    gboolean ok = apply_nede_conf(&lang, &ch);
    ok = apply_theme() && ok;
    ok = apply_wm_theme() && ok;
    ok = apply_gtk_theme(&ch) && ok;
    if (!apply_keyboard()) { g_free(lang); return FALSE; }   /* status already set */
    reconfigure_compositor();

    if (ok) {                                  /* the programs read nede.conf at start */
        if (ch.wallpaper) apply_wallpaper_now();
        if (ch.panel || ch.gtk)   restart_program("nedepanel");     /* GTK theme: they read it at start */
        if (ch.desktop || ch.gtk) restart_program("nedesktop");
    }

    if (!ok) {
        set_status(_("Could not write some configuration files."));
    } else if (allow_restart && (g_strcmp0(lang, A.initial_lang) != 0 || ch.gtk)) {
        g_free(lang);
        restart_self();
        return TRUE;
    } else {
        set_status(_("Settings applied."));
    }
    g_free(lang);
    return ok;
}

static gboolean apply_all_hook(void) { return apply_all(FALSE); }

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
        const char *tab = gtk_stack_get_visible_child_name(GTK_STACK(A.app_stack));
        if (!g_strcmp0(tab, "theme")) {
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.th_scheme), "__keep");
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.th_gtk), THEME_DEFAULT);
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(A.th_wm), THEME_DEFAULT);
        } else if (!g_strcmp0(tab, "windows")) {
            for (int i = 0; i < N_ELEMS(theme_colors); i++) color_set(theme_colors[i].btn, theme_colors[i].def);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(A.border_spin), 1);
            gtk_switch_set_active(GTK_SWITCH(A.anim_switch), TRUE);
        } else if (!g_strcmp0(tab, "wallpaper")) {
            NedeDesktopConfig dc;
            nede_desktop_config_defaults(&dc);
            wallpaper_to_ui(&dc);
            nede_desktop_config_clear(&dc);
        } else if (!g_strcmp0(tab, "panel")) {
            NedePanelConfig pc;
            nede_panel_config_defaults(&pc);
            panel_to_ui(&pc);
            nede_panel_config_clear(&pc);
        } else if (!g_strcmp0(tab, "desktop")) {
            NedeDesktopConfig dc;
            nede_desktop_config_defaults(&dc);
            desktop_to_ui(&dc);
            nede_desktop_config_clear(&dc);
        } else if (!g_strcmp0(tab, "terminal")) {
            NedeTermConfig tc;
            nede_term_config_defaults(&tc);
            terminal_to_ui(&tc);
            nede_term_config_clear(&tc);
        }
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

/* ---- sidebar with group headings ---- */

static const struct { const char *id; const char *label; } NAV[] = {
    { NULL,         N_("Connections")                   },
    { "wifi",       N_("Wi-Fi")                         },
    { "bluetooth",  N_("Bluetooth")                     },
    { "sound",      N_("Sound and audio")               },
    { NULL,         N_("Appearance")                    },
    { "appearance", N_("Appearance and personalization") },
    { NULL,         N_("Security")                      },
    { "security",   N_("Login (ReltenDM)")              },
    { NULL,         N_("System")                        },
    { "keyboard",   N_("Keyboard")                      },
    { "osd",        N_("On-screen display")             },
    { "language",   N_("Language")                      },
    { "about",      N_("About")                         },
    { NULL,         N_("Software update")               },
    { "updates",    N_("NeDE and System")               },
};

static void on_nav_selected(GtkListBox *box, GtkListBoxRow *row, gpointer d) {
    (void)box; (void)d;
    if (!row || A.nav_sync) return;
    const char *id = g_object_get_data(G_OBJECT(row), "page-id");
    if (id) gtk_stack_set_visible_child_name(GTK_STACK(A.stack), id);
}

/* stack changed (--page=, restart, links) -> move the selection */
static void nav_follow_stack(GObject *o, GParamSpec *p, gpointer d) {
    (void)o; (void)p; (void)d;
    const char *cur = gtk_stack_get_visible_child_name(GTK_STACK(A.stack));
    if (!cur || !A.nav) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(A.nav));
    for (GList *l = rows; l; l = l->next) {
        const char *id = g_object_get_data(G_OBJECT(l->data), "page-id");
        if (id && !strcmp(id, cur)) {
            A.nav_sync = TRUE;
            gtk_list_box_select_row(GTK_LIST_BOX(A.nav), GTK_LIST_BOX_ROW(l->data));
            A.nav_sync = FALSE;
            break;
        }
    }
    g_list_free(rows);
}

static GtkWidget *build_nav(void) {
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    A.nav = list;

    for (int i = 0; i < N_ELEMS(NAV); i++) {
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *l = gtk_label_new(NULL);
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        if (!NAV[i].id) {                                  /* group heading */
            char *m = g_markup_printf_escaped("<small><b>%s</b></small>", _(NAV[i].label));
            gtk_label_set_markup(GTK_LABEL(l), m);
            g_free(m);
            gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
            gtk_widget_set_margin_start(l, 12);
            gtk_widget_set_margin_top(l, i == 0 ? 10 : 16);
            gtk_widget_set_margin_bottom(l, 4);
            gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        } else {
            gtk_label_set_text(GTK_LABEL(l), _(NAV[i].label));
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            gtk_widget_set_margin_start(l, 20);
            gtk_widget_set_margin_end(l, 10);
            gtk_widget_set_margin_top(l, 7);
            gtk_widget_set_margin_bottom(l, 7);
            g_object_set_data(G_OBJECT(row), "page-id", (gpointer)NAV[i].id);
        }
        gtk_container_add(GTK_CONTAINER(row), l);
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    g_signal_connect(list, "row-selected", G_CALLBACK(on_nav_selected), NULL);

    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(sw, 260, -1);
    gtk_container_add(GTK_CONTAINER(sw), list);
    return sw;
}

static void build_ui(void) {
    A.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(A.win), _("NeDE Settings"));
    gtk_window_set_icon_name(GTK_WINDOW(A.win), "preferences-system");
    gtk_window_set_default_size(GTK_WINDOW(A.win), 900, 620);
    g_signal_connect(A.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    A.stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(A.stack), page_wifi(),       "wifi");
    gtk_stack_add_named(GTK_STACK(A.stack), page_bluetooth(),  "bluetooth");
    gtk_stack_add_named(GTK_STACK(A.stack), page_sound(),      "sound");
    gtk_stack_add_named(GTK_STACK(A.stack), page_appearance(), "appearance");
    gtk_stack_add_named(GTK_STACK(A.stack), page_security(),   "security");
    gtk_stack_add_named(GTK_STACK(A.stack), page_keyboard(),   "keyboard");
    gtk_stack_add_named(GTK_STACK(A.stack), page_osd(),        "osd");
    gtk_stack_add_named(GTK_STACK(A.stack), page_language(),   "language");
    gtk_stack_add_named(GTK_STACK(A.stack), page_about(),      "about");
    gtk_stack_add_named(GTK_STACK(A.stack), page_updates(),    "updates");

    g_signal_connect(A.stack, "notify::visible-child-name", G_CALLBACK(on_stack_page), NULL);
    g_signal_connect(A.stack, "notify::visible-child-name", G_CALLBACK(nav_follow_stack), NULL);

    GtkWidget *sidebar = build_nav();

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

    const char *page = NULL, *tab = NULL;
    for (int i = 1; i < argc; i++) {
        if (g_str_has_prefix(argv[i], "--page=")) page = argv[i] + 7;
        else if (g_str_has_prefix(argv[i], "--tab=")) tab = argv[i] + 6;
    }

    build_ui();
    load_all();
    refresh_media_ui();
    gtk_widget_show_all(A.win);
    if (!page) page = "wifi";
    /* --tab=terminal alone also selects the page the tab belongs to */
    if (tab) {
        if (gtk_stack_get_child_by_name(GTK_STACK(A.app_stack), tab))      page = "appearance";
        else if (gtk_stack_get_child_by_name(GTK_STACK(A.upd_stack), tab)) page = "updates";
    }
    if (gtk_stack_get_child_by_name(GTK_STACK(A.stack), page))
        gtk_stack_set_visible_child_name(GTK_STACK(A.stack), page);
    if (tab) {
        if (gtk_stack_get_child_by_name(GTK_STACK(A.app_stack), tab))
            gtk_stack_set_visible_child_name(GTK_STACK(A.app_stack), tab);
        else if (gtk_stack_get_child_by_name(GTK_STACK(A.upd_stack), tab))
            gtk_stack_set_visible_child_name(GTK_STACK(A.upd_stack), tab);
    }
    nav_follow_stack(NULL, NULL, NULL);
    on_stack_page(NULL, NULL, NULL);          /* Apply bar for the first page; refresh network pages */
    if (A.auto_check) start_check(TRUE);

    gtk_main();
    g_free(A.initial_lang);
    nede_release_clear(&A.rel);
    return 0;
}
