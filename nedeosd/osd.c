/*
 * nedeosd — on-screen display for volume / brightness / mic mute.
 *
 * No resident daemon: every key press runs `nedeosd <action>`. The first
 * process becomes the primary instance (GApplication, org.nede.OSD), shows
 * the popup and exits when the timeout expires. Presses made while the popup
 * is visible are forwarded to that process, so holding a key just updates
 * the same popup and extends the timer.
 *
 * Usage:
 *   nedeosd volume-up | volume-down | volume-mute | mic-mute
 *   nedeosd brightness-up | brightness-down
 *   nedeosd show [--icon NAME] [--value 0..100] [--text TEXT]
 *
 * Settings: [OSD] section of ~/.config/nede/nede.conf (see NeDE Settings).
 */

#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "../common/nede-common.h"

#define OSD_MARGIN 56

typedef struct {
    GtkApplication *app;
    GtkWidget *win, *icon, *bar, *label;
    guint timer;
    gboolean held;
} Osd;

static Osd O;

/* ---------------------------------------------------------------- */
/*  helpers: run external tools                                      */
/* ---------------------------------------------------------------- */

/* Runs argv with a C locale (pactl/brightnessctl output is translated
 * otherwise). Returns TRUE on exit status 0. *out gets stdout if non-NULL. */
static gboolean run(const char *const *argv, char **out) {
    char **env = g_get_environ();
    env = g_environ_unsetenv(env, "LANGUAGE");
    env = g_environ_setenv(env, "LC_ALL", "C", TRUE);

    int status = 0;
    GSpawnFlags flags = G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL;
    if (!out) flags |= G_SPAWN_STDOUT_TO_DEV_NULL;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, env, flags, NULL, NULL,
                               out, NULL, &status, NULL);
    g_strfreev(env);
    if (!ok) {
        if (out) { g_free(*out); *out = NULL; }
        return FALSE;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* "Volume: front-left: 65536 /  100% / 0.00 dB" -> 100 */
static int parse_percent(const char *s) {
    if (!s) return -1;
    const char *p = strchr(s, '%');
    if (!p) return -1;
    const char *q = p;
    while (q > s && g_ascii_isdigit(q[-1])) q--;
    if (q == p) return -1;
    return atoi(q);
}

/* ---------------------------------------------------------------- */
/*  popup window                                                     */
/* ---------------------------------------------------------------- */

static const char *OSD_CSS =
    "window.nede-osd { background-color: transparent; }"
    ".nede-osd-box { background-color: alpha(@theme_bg_color, 0.94);"
    "  color: @theme_fg_color; border-radius: 14px; padding: 12px 18px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.15); }"
    ".nede-osd-box progressbar trough { min-height: 6px; border-radius: 3px;"
    "  background-color: alpha(@theme_fg_color, 0.18); border: none; }"
    ".nede-osd-box progressbar progress { min-height: 6px; border-radius: 3px;"
    "  background-color: @theme_selected_bg_color; border: none; }";

static void apply_position(GtkWindow *w, const char *pos) {
    gboolean top    = g_str_has_prefix(pos, "top");
    gboolean bottom = g_str_has_prefix(pos, "bottom");
    gboolean left   = g_str_has_suffix(pos, "left");
    gboolean right  = g_str_has_suffix(pos, "right");
    gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_TOP, top);
    gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_BOTTOM, bottom);
    gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_LEFT, left);
    gtk_layer_set_anchor(w, GTK_LAYER_SHELL_EDGE_RIGHT, right);
    gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_TOP, OSD_MARGIN);
    gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_BOTTOM, OSD_MARGIN);
    gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_LEFT, OSD_MARGIN);
    gtk_layer_set_margin(w, GTK_LAYER_SHELL_EDGE_RIGHT, OSD_MARGIN);
}

static void build_window(const NedeOsdConfig *c) {
    static const int icon_px[] = { 24, 32, 48 };
    static const int bar_w[]   = { 140, 200, 280 };

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, OSD_CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "NeDE OSD");
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_accept_focus(GTK_WINDOW(win), FALSE);
    gtk_widget_set_can_focus(win, FALSE);
    gtk_widget_set_app_paintable(win, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "nede-osd");

    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(win));
    if (vis) gtk_widget_set_visual(win, vis);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(GTK_WINDOW(win));
        gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_namespace(GTK_WINDOW(win), "nede-osd");
        gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_layer_set_exclusive_zone(GTK_WINDOW(win), -1);
        apply_position(GTK_WINDOW(win), c->position);
    } else {
        gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
        gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
        gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    }

    /* click-through: the popup never steals pointer events */
    cairo_region_t *empty = cairo_region_create();
    gtk_widget_input_shape_combine_region(win, empty);
    cairo_region_destroy(empty);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "nede-osd-box");
    gtk_container_add(GTK_CONTAINER(win), box);

    O.icon = gtk_image_new_from_icon_name("audio-volume-high-symbolic", GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(O.icon), icon_px[c->size]);
    gtk_box_pack_start(GTK_BOX(box), O.icon, FALSE, FALSE, 0);

    O.bar = gtk_progress_bar_new();
    gtk_widget_set_size_request(O.bar, bar_w[c->size], -1);
    gtk_widget_set_valign(O.bar, GTK_ALIGN_CENTER);
    gtk_widget_set_no_show_all(O.bar, TRUE);
    gtk_box_pack_start(GTK_BOX(box), O.bar, TRUE, TRUE, 0);

    O.label = gtk_label_new("");
    gtk_label_set_width_chars(GTK_LABEL(O.label), 4);
    gtk_label_set_max_width_chars(GTK_LABEL(O.label), 30);
    gtk_label_set_ellipsize(GTK_LABEL(O.label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_no_show_all(O.label, TRUE);
    gtk_box_pack_start(GTK_BOX(box), O.label, FALSE, FALSE, 0);

    O.win = win;
}

static gboolean hide_cb(gpointer data) {
    (void)data;
    O.timer = 0;
    if (O.win) { gtk_widget_destroy(O.win); O.win = NULL; }
    if (O.held) {
        O.held = FALSE;
        g_application_release(G_APPLICATION(O.app));   /* lets the process exit */
    }
    return G_SOURCE_REMOVE;
}

/* value < 0: no bar. full: value that corresponds to a full bar.
 * text: shown instead of the percentage when non-NULL. */
static void osd_show(const NedeOsdConfig *c, const char *icon, int value, int full,
                     const char *text) {
    if (!c->enabled) return;

    if (!O.win) build_window(c);
    else if (gtk_layer_is_supported()) apply_position(GTK_WINDOW(O.win), c->position);

    gtk_image_set_from_icon_name(GTK_IMAGE(O.icon), icon, GTK_ICON_SIZE_DIALOG);

    if (value >= 0) {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(O.bar),
            NEDE_CLAMP((double)value / (full > 0 ? full : 100), 0.0, 1.0));
        gtk_widget_set_visible(O.bar, TRUE);
    } else {
        gtk_widget_set_visible(O.bar, FALSE);
    }

    char buf[16];
    const char *label_text = text;
    if (!label_text && value >= 0 && c->show_percent) {
        g_snprintf(buf, sizeof buf, "%d%%", value);
        label_text = buf;
    }
    if (label_text) gtk_label_set_text(GTK_LABEL(O.label), label_text);
    gtk_widget_set_visible(O.label, label_text != NULL);

    gtk_widget_show_all(O.win);

    if (O.timer) g_source_remove(O.timer);
    O.timer = g_timeout_add((guint)c->timeout, hide_cb, NULL);
    if (!O.held) { O.held = TRUE; g_application_hold(G_APPLICATION(O.app)); }
}

/* ---------------------------------------------------------------- */
/*  actions                                                          */
/* ---------------------------------------------------------------- */

static int vol_get(gboolean *muted) {
    char *out = NULL;
    const char *v[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
    if (!run(v, &out)) { g_free(out); return -1; }
    int vol = parse_percent(out);
    g_free(out);

    if (muted) {
        const char *m[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
        out = NULL;
        *muted = run(m, &out) && out && strstr(out, "yes") != NULL;
        g_free(out);
    }
    return vol;
}

static void show_error(const NedeOsdConfig *c, const char *msg) {
    osd_show(c, "dialog-warning-symbolic", -1, 100, msg);
}

/* dir: +1 up, -1 down, 0 toggle mute */
static void act_volume(const NedeOsdConfig *c, int dir) {
    gboolean muted = FALSE;
    int vol = vol_get(&muted);
    if (vol < 0) { show_error(c, _("Audio unavailable (is pactl installed?)")); return; }

    if (dir == 0) {
        const char *t[] = { "pactl", "set-sink-mute", "@DEFAULT_SINK@", "toggle", NULL };
        run(t, NULL);
    } else {
        int nv = NEDE_CLAMP(vol + dir * c->volume_step, 0, c->max_volume);
        char arg[16];
        g_snprintf(arg, sizeof arg, "%d%%", nv);
        const char *s[] = { "pactl", "set-sink-volume", "@DEFAULT_SINK@", arg, NULL };
        run(s, NULL);
        if (muted && dir > 0) {
            const char *u[] = { "pactl", "set-sink-mute", "@DEFAULT_SINK@", "0", NULL };
            run(u, NULL);
        }
    }

    vol = vol_get(&muted);
    if (vol < 0) vol = 0;
    const char *icon = muted ? "audio-volume-muted-symbolic" :
                       vol <= 33 ? "audio-volume-low-symbolic" :
                       vol <= 66 ? "audio-volume-medium-symbolic" :
                                   "audio-volume-high-symbolic";
    osd_show(c, icon, muted ? 0 : vol, c->max_volume, muted ? _("Muted") : NULL);
}

static void act_mic(const NedeOsdConfig *c) {
    const char *t[] = { "pactl", "set-source-mute", "@DEFAULT_SOURCE@", "toggle", NULL };
    if (!run(t, NULL)) { show_error(c, _("Microphone unavailable")); return; }
    char *out = NULL;
    const char *g[] = { "pactl", "get-source-mute", "@DEFAULT_SOURCE@", NULL };
    gboolean muted = run(g, &out) && out && strstr(out, "yes") != NULL;
    g_free(out);
    osd_show(c, muted ? "microphone-sensitivity-muted-symbolic"
                      : "microphone-sensitivity-high-symbolic",
             -1, 100, muted ? _("Microphone muted") : _("Microphone on"));
}

static int bright_get(void) {
    char *out = NULL;
    const char *a[] = { "brightnessctl", "-m", NULL };   /* dev,class,cur,NN%,max */
    int p = run(a, &out) ? parse_percent(out) : -1;
    g_free(out);
    return p;
}

static void act_brightness(const NedeOsdConfig *c, int dir) {
    int cur = bright_get();
    if (cur < 0) { show_error(c, _("Brightness unavailable (is brightnessctl installed?)")); return; }
    int nv = NEDE_CLAMP(cur + dir * c->brightness_step, 1, 100);   /* never fully black */
    char arg[16];
    g_snprintf(arg, sizeof arg, "%d%%", nv);
    const char *s[] = { "brightnessctl", "-q", "set", arg, NULL };
    if (!run(s, NULL)) { show_error(c, _("Cannot change brightness")); return; }
    int now = bright_get();
    osd_show(c, "display-brightness-symbolic", now < 0 ? nv : now, 100, NULL);
}

/* ---------------------------------------------------------------- */
/*  command line                                                     */
/* ---------------------------------------------------------------- */

static void print_usage(GApplicationCommandLine *cl) {
    g_application_command_line_print(cl,
        "Usage: nedeosd ACTION\n"
        "  volume-up | volume-down | volume-mute | mic-mute\n"
        "  brightness-up | brightness-down\n"
        "  show [--icon NAME] [--value 0..100] [--text TEXT]\n");
}

static int on_command_line(GApplication *app, GApplicationCommandLine *cl, gpointer data) {
    (void)app; (void)data;
    int argc = 0;
    char **argv = g_application_command_line_get_arguments(cl, &argc);
    int status = 0;

    if (argc < 2 || g_strcmp0(argv[1], "--help") == 0 || g_strcmp0(argv[1], "-h") == 0) {
        print_usage(cl);
        status = argc < 2 ? 1 : 0;
        g_strfreev(argv);
        return status;
    }

    GKeyFile *kf = nede_config_load();
    NedeOsdConfig c;
    nede_osd_config_load(kf, &c);
    g_key_file_free(kf);

    const char *a = argv[1];
    if      (g_strcmp0(a, "volume-up") == 0)       act_volume(&c, +1);
    else if (g_strcmp0(a, "volume-down") == 0)     act_volume(&c, -1);
    else if (g_strcmp0(a, "volume-mute") == 0)     act_volume(&c, 0);
    else if (g_strcmp0(a, "mic-mute") == 0)        act_mic(&c);
    else if (g_strcmp0(a, "brightness-up") == 0)   act_brightness(&c, +1);
    else if (g_strcmp0(a, "brightness-down") == 0) act_brightness(&c, -1);
    else if (g_strcmp0(a, "show") == 0) {
        const char *icon = "dialog-information-symbolic", *text = NULL;
        int value = -1;
        for (int i = 2; i < argc; i++) {
            if (g_strcmp0(argv[i], "--icon") == 0 && i + 1 < argc) icon = argv[++i];
            else if (g_strcmp0(argv[i], "--text") == 0 && i + 1 < argc) text = argv[++i];
            else if (g_strcmp0(argv[i], "--value") == 0 && i + 1 < argc)
                value = NEDE_CLAMP(atoi(argv[++i]), 0, 100);
        }
        osd_show(&c, icon, value, 100, text);
    } else {
        print_usage(cl);
        status = 1;
    }

    nede_osd_config_clear(&c);
    g_strfreev(argv);
    return status;
}

int main(int argc, char **argv) {
    nede_i18n_init();
    gtk_disable_setlocale();

    O.app = gtk_application_new("org.nede.OSD", G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(O.app, "command-line", G_CALLBACK(on_command_line), NULL);
    int rc = g_application_run(G_APPLICATION(O.app), argc, argv);
    g_object_unref(O.app);
    return rc;
}
