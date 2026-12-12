/*
 * NedePanel — GTK3 + gtk-layer-shell panel
 *
 * Build:
 *   gcc -O2 -Wall -Wextra panel.c -o nedepanel \
 *       $(pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0)
 *
 * Runtime tools:
 *   nmcli          (NetworkManager)   — Wi-Fi / network
 *   pactl          (PulseAudio or pipewire-pulse) — volume / output devices
 *   wlrctl                            — task list
 *   powerprofilesctl (optional)       — power profiles in battery popup
 *   notify-send      (optional)       — low battery warning
 *   librsvg / gdk-pixbuf SVG loader   — panel icons are embedded SVG
 *
 * All external commands run asynchronously (GSubprocess, no shell),
 * so the UI never blocks and nothing is built from user strings via system().
 */

#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include "../common/nede-common.h"

#define PANEL_HEIGHT (cfg.height)          /* [Panel] height in nede.conf, 24..64 */
#define POPUP_GAP    4
#define BAT_SYSFS    "/sys/class/power_supply"
#define UNUSED       G_GNUC_UNUSED

/* ====================================================================== */
/*  TYPES / GLOBAL STATE                                                  */
/* ====================================================================== */

typedef enum {
    POPUP_NONE, POPUP_VOLUME, POPUP_BATTERY, POPUP_NETWORK, POPUP_CALENDAR
} PopupKind;

/* Widgets that exist only while a popup is open. Zeroed on popup destroy,
 * so async callbacks simply check for NULL. */
typedef struct {
    /* network */
    GtkWidget *wifi_list, *wifi_scroll, *wifi_status, *wifi_switch;
    GtkWidget *pass_box, *pass_label, *pass_entry;
    gboolean   wifi_updating;
    char      *pending_ssid;
    /* volume */
    GtkWidget *vol_scale, *vol_value, *vol_mute, *vol_devices;
    gboolean   vol_updating;
    guint      vol_timer;
    int        vol_pending;
    /* battery */
    GtkWidget *prof_btn[3];
} PopupState;

typedef struct {
    GtkWidget *panel, *task_list, *time_label;
    GtkWidget *volume_icon, *battery_icon, *network_icon;

    GtkWidget *popup;
    PopupKind  popup_kind;
    PopupState ps;

    int        volume;
    gboolean   muted, volume_known;
    char      *last_windows;
    gboolean   windows_busy;
    gboolean   bat_notified;
} PanelState;

static PanelState W;

/* [Panel] section of ~/.config/nede/nede.conf (see NeDE Settings -> Appearance -> Panel) */
static NedePanelConfig cfg;
static int icon_px = 16;
static gboolean panel_at_top(void) { return g_strcmp0(cfg.position, "top") == 0; }

/* "WAYLAND_DISPLAY=<socket>" passed to wlrctl via env(1). Default wayland-0
 * (as in the original panel); override with NEDEPANEL_WL_DISPLAY=<socket>. */
static char *wlr_env = NULL;

static const char *PROFILES[3]       = { "power-saver", "balanced", "performance" };
static const char *PROFILE_LABELS[3] = { N_("Saver"), N_("Balanced"), N_("Performance") };

/* ====================================================================== */
/*  ASYNC COMMAND RUNNER                                                  */
/* ====================================================================== */

typedef void (*CmdDone)(int status, const char *out, const char *err, gpointer data);

typedef struct {
    CmdDone      cb;
    gpointer     data;
    GSubprocess *proc;
} CmdCtx;

static GSubprocessLauncher *launcher(void) {
    static GSubprocessLauncher *l = NULL;
    if (!l) {
        l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                      G_SUBPROCESS_FLAGS_STDERR_PIPE);
        /* English messages so we can parse "yes/enabled/Mute: yes" etc. */
        g_subprocess_launcher_unsetenv(l, "LC_ALL");
        g_subprocess_launcher_unsetenv(l, "LANGUAGE");
        g_subprocess_launcher_setenv(l, "LC_MESSAGES", "C", TRUE);
    }
    return l;
}

static void cmd_finished(GObject *src, GAsyncResult *res, gpointer user) {
    CmdCtx *c = user;
    char *out = NULL, *err = NULL;
    GError *e = NULL;
    int status = -1;

    if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, &err, &e)) {
        if (g_subprocess_get_if_exited(c->proc))
            status = g_subprocess_get_exit_status(c->proc);
    }
    if (c->cb)
        c->cb(status, out ? out : "", err ? err : (e ? e->message : ""), c->data);

    g_free(out);
    g_free(err);
    g_clear_error(&e);
    g_object_unref(c->proc);
    g_free(c);
}

static void run_cmd(const char *const *argv, CmdDone cb, gpointer data) {
    GError *e = NULL;
    GSubprocess *p = g_subprocess_launcher_spawnv(launcher(), argv, &e);
    if (!p) {
        if (cb) cb(-1, "", e ? e->message : "spawn failed", data);
        g_clear_error(&e);
        return;
    }
    CmdCtx *c = g_new0(CmdCtx, 1);
    c->cb = cb;
    c->data = data;
    c->proc = p;
    g_subprocess_communicate_utf8_async(p, NULL, NULL, cmd_finished, c);
}

#define RUN(cb, data, ...) run_cmd((const char *const[]){ __VA_ARGS__, NULL }, (cb), (data))

/* ====================================================================== */
/*  SMALL UTILITIES                                                       */
/* ====================================================================== */

static void clear_container(GtkWidget *c) {
    gtk_container_foreach(GTK_CONTAINER(c), (GtkCallback)gtk_widget_destroy, NULL);
}

static char *first_line(const char *s) {
    const char *nl = strchr(s, '\n');
    char *r = nl ? g_strndup(s, nl - s) : g_strdup(s);
    return g_strstrip(r);
}

/* Split one line of `nmcli -t` output. "\:" -> ':', "\\" -> '\'.
 * At most `max` fields; the last one keeps any remaining ':' characters. */
static char **split_terse(const char *line, int max) {
    GPtrArray *a = g_ptr_array_new();
    GString *cur = g_string_new(NULL);
    for (const char *p = line; *p; p++) {
        if (*p == '\\' && p[1]) {
            g_string_append_c(cur, p[1]);
            p++;
        } else if (*p == ':' && (int)a->len < max - 1) {
            g_ptr_array_add(a, g_string_free(cur, FALSE));
            cur = g_string_new(NULL);
        } else {
            g_string_append_c(cur, *p);
        }
    }
    g_ptr_array_add(a, g_string_free(cur, FALSE));
    g_ptr_array_add(a, NULL);
    return (char **)g_ptr_array_free(a, FALSE);
}

/* ====================================================================== */
/*  VOLUME — core (pactl)                                                 */
/* ====================================================================== */

/* ====================================================================== */
/*  SVG ICONS (embedded, recoloured to the theme's text colour)           */
/* ====================================================================== */
/* Needs the SVG pixbuf loader at runtime (librsvg). Glyphs are drawn on a
 * 16x16 grid with "currentColor", which svg_set() swaps for the real colour.
 * Numbers are written as integers/literals only: printf("%f") would emit a
 * decimal comma in some locales and break the SVG. */

#define ICON_SIZE (icon_px)                /* grows with the panel height */
#define SVG(body) \
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16' fill='none' " \
    "stroke='currentColor' stroke-width='1.5' stroke-linecap='round' stroke-linejoin='round'>" \
    body "</svg>"

#define SVG_SPEAKER "<path d='M2 6v4h2.5L8 13V3L4.5 6z' fill='currentColor'/>"
#define SVG_WAVE1   "<path d='M10.5 5.5a3.5 3.5 0 0 1 0 5'/>"
#define SVG_WAVE2   "<path d='M12.5 3.5a6 6 0 0 1 0 9'/>"

static const char *ICON_VOL_NONE = SVG(SVG_SPEAKER);
static const char *ICON_VOL_LOW  = SVG(SVG_SPEAKER SVG_WAVE1);
static const char *ICON_VOL_HIGH = SVG(SVG_SPEAKER SVG_WAVE1 SVG_WAVE2);
static const char *ICON_VOL_MUTE = SVG(SVG_SPEAKER "<path d='M10.5 6l4 4M14.5 6l-4 4'/>");

#define SVG_WIFI_DOT  "<circle cx='8' cy='13' r='1.1' fill='currentColor' stroke='none'/>"
#define SVG_WIFI_A1   "<path d='M5.9 10.9a3 3 0 0 1 4.2 0'/>"
#define SVG_WIFI_A2   "<path d='M3.8 8.8a6 6 0 0 1 8.5 0'/>"
#define SVG_WIFI_A3   "<path d='M1.6 6.6a9 9 0 0 1 12.7 0'/>"

static const char *ICON_NET_WIFI = SVG(SVG_WIFI_DOT SVG_WIFI_A1 SVG_WIFI_A2 SVG_WIFI_A3);
static const char *ICON_NET_BUSY = SVG(SVG_WIFI_DOT SVG_WIFI_A1
    "<g stroke-opacity='0.35'>" SVG_WIFI_A2 SVG_WIFI_A3 "</g>");
static const char *ICON_NET_OFF  = SVG("<g opacity='0.45'>" SVG_WIFI_DOT SVG_WIFI_A1 SVG_WIFI_A2 SVG_WIFI_A3
    "</g><path d='M2.5 2.5l11 11'/>");
static const char *ICON_NET_ETH  = SVG("<path d='M3.5 3h9v6.5h-2v2h-5v-2h-2z'/>"
    "<path d='M6.5 5.5v2M8 5.5v2M9.5 5.5v2M8 11.5V14'/>");

static const char *ICON_AC       = SVG("<path d='M6 2v3M10 2v3'/><path d='M4.5 5h7v3a3.5 3.5 0 0 1-7 0z'/>"
    "<path d='M8 11.5V14'/>");
static const char *ICON_START    = SVG("<g fill='currentColor' stroke='none'>"
    "<rect x='2.5' y='2.5' width='4.5' height='4.5' rx='1'/><rect x='9' y='2.5' width='4.5' height='4.5' rx='1'/>"
    "<rect x='2.5' y='9' width='4.5' height='4.5' rx='1'/><rect x='9' y='9' width='4.5' height='4.5' rx='1'/></g>");

/* Render `svg` (with "currentColor") into a GtkImage, in the image's text colour. */
static void svg_set(GtkWidget *image, const char *svg) {
    GdkRGBA c;
    gtk_style_context_get_color(gtk_widget_get_style_context(image),
                                gtk_widget_get_state_flags(image), &c);
    char *col = g_strdup_printf("rgb(%d,%d,%d)", (int)(c.red * 255 + 0.5),
                                (int)(c.green * 255 + 0.5), (int)(c.blue * 255 + 0.5));
    char **parts = g_strsplit(svg, "currentColor", -1);
    char *data = g_strjoinv(col, parts);
    g_strfreev(parts);
    g_free(col);

    int scale = gtk_widget_get_scale_factor(image);
    GInputStream *in = g_memory_input_stream_new_from_data(data, -1, g_free);  /* owns data */
    GdkPixbuf *pb = gdk_pixbuf_new_from_stream_at_scale(in, ICON_SIZE * scale, ICON_SIZE * scale,
                                                        TRUE, NULL, NULL);
    g_object_unref(in);
    if (pb) {
        cairo_surface_t *s = gdk_cairo_surface_create_from_pixbuf(pb, scale, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(image), s);
        cairo_surface_destroy(s);
        g_object_unref(pb);
    }
}

/* Tooltip goes on the parent button: GtkImage has no window of its own. */
static void icon_tip(GtkWidget *image, const char *text) {
    GtkWidget *p = gtk_widget_get_parent(image);
    if (p) gtk_widget_set_tooltip_text(p, text);
}

static void volume_refresh(void);

static void volume_ui_update(void) {
    char tip[96];
    const char *icon;
    if (!W.volume_known) {
        icon = ICON_VOL_NONE;
        g_strlcpy(tip, _("Volume unavailable (pactl)"), sizeof tip);
    } else if (W.muted) {
        icon = ICON_VOL_MUTE;
        g_strlcpy(tip, _("Muted"), sizeof tip);
    } else {
        icon = W.volume == 0 ? ICON_VOL_NONE : (W.volume <= 50 ? ICON_VOL_LOW : ICON_VOL_HIGH);
        snprintf(tip, sizeof tip, _("Volume: %d%%"), W.volume);
    }
    svg_set(W.volume_icon, icon);
    icon_tip(W.volume_icon, tip);

    PopupState *ps = &W.ps;
    if (ps->vol_scale) {
        if (!ps->vol_timer) {               /* don't fight an active drag */
            ps->vol_updating = TRUE;
            gtk_range_set_value(GTK_RANGE(ps->vol_scale), W.volume);
            ps->vol_updating = FALSE;
        }
        char v[16];
        snprintf(v, sizeof v, "%d%%", W.volume);
        gtk_label_set_text(GTK_LABEL(ps->vol_value), v);
        gtk_button_set_label(GTK_BUTTON(ps->vol_mute), W.muted ? _("Unmute") : _("Mute"));
    }
}

static void mute_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    if (st == 0) W.muted = strstr(out, "yes") != NULL;
    volume_ui_update();
}

static void vol_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    if (st != 0) {
        W.volume_known = FALSE;
        volume_ui_update();
        return;
    }
    const char *p = strchr(out, '%');
    if (p) {
        const char *s = p;
        while (s > out && g_ascii_isdigit(s[-1])) s--;
        W.volume = atoi(s);
        W.volume_known = TRUE;
    }
    RUN(mute_done, NULL, "pactl", "get-sink-mute", "@DEFAULT_SINK@");
}

static void volume_refresh(void) {
    RUN(vol_done, NULL, "pactl", "get-sink-volume", "@DEFAULT_SINK@");
}

static void after_cmd_refresh(int s UNUSED, const char *o UNUSED, const char *e UNUSED, gpointer d UNUSED) {
    volume_refresh();
}

static void set_volume_abs(int v, gboolean refresh) {
    char pct[16];
    v = CLAMP(v, 0, 100);
    snprintf(pct, sizeof pct, "%d%%", v);
    RUN(refresh ? after_cmd_refresh : NULL, NULL, "pactl", "set-sink-volume", "@DEFAULT_SINK@", pct);
}

/* ====================================================================== */
/*  POPUP INFRASTRUCTURE (one popup at a time, as a layer-shell surface)  */
/* ====================================================================== */

static void on_popup_destroy(GtkWidget *popup UNUSED, gpointer d UNUSED) {
    PopupState *ps = &W.ps;
    if (ps->vol_timer) {                    /* flush a pending slider value */
        g_source_remove(ps->vol_timer);
        set_volume_abs(ps->vol_pending, FALSE);
    }
    g_free(ps->pending_ssid);
    memset(ps, 0, sizeof *ps);
    W.popup = NULL;
    W.popup_kind = POPUP_NONE;
}

static gboolean on_popup_key(GtkWidget *w, GdkEventKey *ev, gpointer d UNUSED) {
    if (ev->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(w);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_popup_focus_out(GtkWidget *w, GdkEventFocus *ev UNUSED, gpointer d UNUSED) {
    gtk_widget_destroy(w);
    return FALSE;
}

/* Returns the content box, or NULL if the click just closed the popup. */
static GtkWidget *popup_open(GtkWidget *anchor, PopupKind kind, int width) {
    if (W.popup) {
        PopupKind old = W.popup_kind;
        gtk_widget_destroy(W.popup);        /* resets W.popup via on_popup_destroy */
        if (old == kind) return NULL;
    }

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *gw = GTK_WINDOW(win);
    gtk_window_set_decorated(gw, FALSE);
    gtk_window_set_resizable(gw, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "popup");

    gtk_layer_init_for_window(gw);
    gtk_layer_set_layer(gw, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(gw, "panel-popup");
    gtk_layer_set_exclusive_zone(gw, -1);
    gtk_layer_set_keyboard_mode(gw, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    GtkLayerShellEdge edge = panel_at_top() ? GTK_LAYER_SHELL_EDGE_TOP : GTK_LAYER_SHELL_EDGE_BOTTOM;
    gtk_layer_set_anchor(gw, edge, TRUE);
    gtk_layer_set_margin(gw, edge, PANEL_HEIGHT + POPUP_GAP);

    /* Align to the button; indicators on the right half grow leftwards. */
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(anchor, W.panel, 0, 0, &x, &y);
    int bw = gtk_widget_get_allocated_width(anchor);
    int pw = gtk_widget_get_allocated_width(W.panel);
    if (x + bw / 2 > pw / 2) {
        gtk_layer_set_anchor(gw, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_margin(gw, GTK_LAYER_SHELL_EDGE_RIGHT, MAX(0, pw - (x + bw)));
    } else {
        gtk_layer_set_anchor(gw, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_margin(gw, GTK_LAYER_SHELL_EDGE_LEFT, MAX(0, x));
    }

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_widget_set_size_request(box, width, -1);
    gtk_container_add(GTK_CONTAINER(win), box);

    g_signal_connect(win, "destroy", G_CALLBACK(on_popup_destroy), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_popup_key), NULL);
    g_signal_connect(win, "focus-out-event", G_CALLBACK(on_popup_focus_out), NULL);

    W.popup = win;
    W.popup_kind = kind;
    return box;
}

/* ====================================================================== */
/*  VOLUME POPUP                                                          */
/* ====================================================================== */

typedef struct { char *name, *desc; } Sink;

static void sink_free(gpointer p) {
    Sink *s = p;
    g_free(s->name);
    g_free(s->desc);
    g_free(s);
}

static void devices_refresh(void);

static void after_sink_set(int s UNUSED, const char *o UNUSED, const char *e UNUSED, gpointer d UNUSED) {
    devices_refresh();
    volume_refresh();
}

static void on_sink_clicked(GtkWidget *b, gpointer d UNUSED) {
    const char *name = g_object_get_data(G_OBJECT(b), "sink");
    if (name) RUN(after_sink_set, NULL, "pactl", "set-default-sink", name);
}

static void default_sink_done(int st, const char *out, const char *err UNUSED, gpointer d) {
    GPtrArray *sinks = d;
    PopupState *ps = &W.ps;

    if (ps->vol_devices) {
        char *def = st == 0 ? g_strstrip(g_strdup(out)) : g_strdup("");
        clear_container(ps->vol_devices);

        for (guint i = 0; i < sinks->len; i++) {
            Sink *s = g_ptr_array_index(sinks, i);
            char *text = g_strdup_printf("%s%s", strcmp(s->name, def) == 0 ? "● " : "   ",
                                         s->desc ? s->desc : s->name);
            GtkWidget *b = gtk_button_new_with_label(text);
            g_free(text);
            gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
            GtkWidget *lbl = gtk_bin_get_child(GTK_BIN(b));
            gtk_widget_set_halign(lbl, GTK_ALIGN_START);
            gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), 32);
            g_object_set_data_full(G_OBJECT(b), "sink", g_strdup(s->name), g_free);
            g_signal_connect(b, "clicked", G_CALLBACK(on_sink_clicked), NULL);
            gtk_box_pack_start(GTK_BOX(ps->vol_devices), b, FALSE, FALSE, 0);
        }
        if (!sinks->len) {
            GtkWidget *l = gtk_label_new(_("No output devices"));
            gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
            gtk_box_pack_start(GTK_BOX(ps->vol_devices), l, FALSE, FALSE, 0);
        }
        gtk_widget_show_all(ps->vol_devices);
        g_free(def);
    }
    g_ptr_array_free(sinks, TRUE);
}

static void sinks_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    if (!W.ps.vol_devices) return;

    GPtrArray *sinks = g_ptr_array_new_with_free_func(sink_free);
    if (st == 0) {
        Sink *cur = NULL;
        char **lines = g_strsplit(out, "\n", -1);
        for (char **l = lines; *l; l++) {
            if (g_str_has_prefix(*l, "Sink #")) {
                cur = g_new0(Sink, 1);
                g_ptr_array_add(sinks, cur);
            } else if (cur && g_str_has_prefix(*l, "\tName: ")) {
                cur->name = g_strdup(*l + 7);
            } else if (cur && g_str_has_prefix(*l, "\tDescription: ")) {
                cur->desc = g_strdup(*l + 14);
            }
        }
        g_strfreev(lines);
    }
    for (guint i = sinks->len; i > 0; i--) {
        Sink *s = g_ptr_array_index(sinks, i - 1);
        if (!s->name) g_ptr_array_remove_index(sinks, i - 1);
    }
    RUN(default_sink_done, sinks, "pactl", "get-default-sink");
}

static void devices_refresh(void) {
    RUN(sinks_done, NULL, "pactl", "list", "sinks");
}

static gboolean vol_apply_cb(gpointer d UNUSED) {
    W.ps.vol_timer = 0;
    set_volume_abs(W.ps.vol_pending, FALSE);
    return G_SOURCE_REMOVE;
}

static void on_volume_scale_changed(GtkRange *r, gpointer d UNUSED) {
    if (W.ps.vol_updating) return;
    int v = (int)gtk_range_get_value(r);
    W.volume = v;
    W.volume_known = TRUE;
    W.ps.vol_pending = v;
    if (!W.ps.vol_timer)                    /* debounce: don't spawn per pixel */
        W.ps.vol_timer = g_timeout_add(60, vol_apply_cb, NULL);
    volume_ui_update();
}

static void on_mute_clicked(GtkWidget *b UNUSED, gpointer d UNUSED) {
    RUN(after_cmd_refresh, NULL, "pactl", "set-sink-mute", "@DEFAULT_SINK@", "toggle");
}

static void show_volume_popup(GtkWidget *btn, gpointer d UNUSED) {
    GtkWidget *box = popup_open(btn, POPUP_VOLUME, 280);
    if (!box) return;
    PopupState *ps = &W.ps;

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *title = gtk_label_new(_("Volume"));
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_hexpand(title, TRUE);
    ps->vol_value = gtk_label_new("--");
    gtk_box_pack_start(GTK_BOX(hdr), title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), ps->vol_value, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

    ps->vol_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(ps->vol_scale), FALSE);
    ps->vol_updating = TRUE;
    gtk_range_set_value(GTK_RANGE(ps->vol_scale), W.volume);
    ps->vol_updating = FALSE;
    g_signal_connect(ps->vol_scale, "value-changed", G_CALLBACK(on_volume_scale_changed), NULL);
    gtk_box_pack_start(GTK_BOX(box), ps->vol_scale, FALSE, FALSE, 0);

    ps->vol_mute = gtk_button_new_with_label(W.muted ? _("Unmute") : _("Mute"));
    g_signal_connect(ps->vol_mute, "clicked", G_CALLBACK(on_mute_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(box), ps->vol_mute, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
    GtkWidget *dl = gtk_label_new(_("Output device"));
    gtk_widget_set_halign(dl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(dl), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), dl, FALSE, FALSE, 0);
    ps->vol_devices = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_pack_start(GTK_BOX(box), ps->vol_devices, FALSE, FALSE, 0);

    gtk_widget_show_all(W.popup);
    volume_ui_update();
    volume_refresh();
    devices_refresh();
}

/* Scroll on the indicator changes volume, middle click toggles mute. */
static gboolean on_volume_scroll(GtkWidget *w UNUSED, GdkEventScroll *ev, gpointer d UNUSED) {
    int step = 0;
    if (ev->direction == GDK_SCROLL_UP)          step = 5;
    else if (ev->direction == GDK_SCROLL_DOWN)   step = -5;
    else if (ev->direction == GDK_SCROLL_SMOOTH) step = ev->delta_y < 0 ? 5 : (ev->delta_y > 0 ? -5 : 0);
    if (!step) return FALSE;

    W.volume = CLAMP(W.volume + step, 0, 100);
    W.volume_known = TRUE;
    set_volume_abs(W.volume, TRUE);
    volume_ui_update();
    return TRUE;
}

static gboolean on_volume_press(GtkWidget *w UNUSED, GdkEventButton *ev, gpointer d UNUSED) {
    if (ev->button == 2) {
        on_mute_clicked(NULL, NULL);
        return TRUE;
    }
    return FALSE;
}

/* ====================================================================== */
/*  BATTERY (sysfs) + POWER PROFILES                                      */
/* ====================================================================== */

typedef struct {
    gboolean found, ac, has_time;
    int      capacity, health, cycles;
    char     status[24];
    double   hours;
} BatInfo;

static gboolean read_text(const char *dir, const char *file, char *buf, size_t n) {
    char *path = g_build_filename(dir, file, NULL);
    char *c = NULL;
    gboolean ok = g_file_get_contents(path, &c, NULL, NULL);
    if (ok) {
        g_strstrip(c);
        g_strlcpy(buf, c, n);
    }
    g_free(c);
    g_free(path);
    return ok;
}

static gboolean read_ll(const char *dir, const char *file, long long *v) {
    char b[64];
    if (!read_text(dir, file, b, sizeof b)) return FALSE;
    *v = g_ascii_strtoll(b, NULL, 10);
    return TRUE;
}

static void read_battery(BatInfo *b) {
    memset(b, 0, sizeof *b);
    GDir *d = g_dir_open(BAT_SYSFS, 0, NULL);
    if (!d) return;

    char bat_dir[256] = "";
    const char *n;
    while ((n = g_dir_read_name(d))) {
        char *dir = g_build_filename(BAT_SYSFS, n, NULL);
        char type[32] = "", scope[32] = "";
        read_text(dir, "type", type, sizeof type);
        if (!strcmp(type, "Battery")) {
            read_text(dir, "scope", scope, sizeof scope);
            if (strcmp(scope, "Device") && !b->found) {   /* skip wireless mice etc. */
                g_strlcpy(bat_dir, dir, sizeof bat_dir);
                b->found = TRUE;
            }
        } else if (!strcmp(type, "Mains")) {
            long long on;
            if (read_ll(dir, "online", &on) && on) b->ac = TRUE;
        }
        g_free(dir);
    }
    g_dir_close(d);
    if (!b->found) return;

    long long v = 0, now = 0, full = 0, design = 0, rate = 0;
    if (read_ll(bat_dir, "capacity", &v)) b->capacity = (int)v;
    read_text(bat_dir, "status", b->status, sizeof b->status);

    if (read_ll(bat_dir, "energy_now", &now)) {
        read_ll(bat_dir, "energy_full", &full);
        read_ll(bat_dir, "energy_full_design", &design);
        read_ll(bat_dir, "power_now", &rate);
    } else if (read_ll(bat_dir, "charge_now", &now)) {
        read_ll(bat_dir, "charge_full", &full);
        read_ll(bat_dir, "charge_full_design", &design);
        read_ll(bat_dir, "current_now", &rate);
    }
    if (rate < 0) rate = -rate;

    if (rate > 0 && full > 0) {
        if (!strcmp(b->status, "Discharging")) {
            b->hours = (double)now / (double)rate;
            b->has_time = TRUE;
        } else if (!strcmp(b->status, "Charging")) {
            b->hours = (double)(full - now) / (double)rate;
            b->has_time = TRUE;
        }
    }
    if (design > 0 && full > 0) b->health = (int)(100.0 * full / design + 0.5);
    if (read_ll(bat_dir, "cycle_count", &v) && v > 0) b->cycles = (int)v;
}

/* sysfs reports English status words; they are compared as-is elsewhere and
 * translated only for display. */
static const char *bat_status_label(const char *s) {
    if (!s || !s[0])                    return _("Unknown");
    if (!strcmp(s, "Charging"))         return _("Charging");
    if (!strcmp(s, "Discharging"))      return _("Discharging");
    if (!strcmp(s, "Full"))             return _("Full");
    if (!strcmp(s, "Not charging"))     return _("Not charging");
    return s;
}

static void battery_label_update(const BatInfo *b) {
    if (!b->found) {
        svg_set(W.battery_icon, ICON_AC);
        icon_tip(W.battery_icon, _("AC power (no battery)"));
        return;
    }

    gboolean charging = !strcmp(b->status, "Charging");
    gboolean low = !strcmp(b->status, "Discharging") && b->capacity <= 15;

    /* fill width in tenths of a pixel (max 8.0), formatted without printf("%f") */
    int w10 = CLAMP(b->capacity, 0, 100) * 80 / 100;
    if (b->capacity > 0 && w10 < 5) w10 = 5;

    char *svg = g_strdup_printf(
        SVG("<rect x='1.5' y='4.5' width='11' height='7' rx='1.5'/>"
            "<path d='M14.5 7v2'/>"
            "<rect x='3' y='6' width='%d.%d' height='4' rx='0.6' fill='%s' stroke='none' fill-opacity='%s'/>"
            "%s"),
        w10 / 10, w10 % 10,
        low ? "#e5534b" : "currentColor",
        charging ? "0.5" : "1",
        charging ? "<path d='M8.6 5.2L5.6 8.4h2.1l-.6 2.4 3.3-3.4H8.3z' fill='currentColor' stroke='none'/>" : "");
    svg_set(W.battery_icon, svg);
    g_free(svg);

    char tip[96];
    snprintf(tip, sizeof tip, _("Battery: %d%% (%s)"), b->capacity, bat_status_label(b->status));
    icon_tip(W.battery_icon, tip);
}

static void battery_check_low(const BatInfo *b) {
    gboolean discharging = b->found && !strcmp(b->status, "Discharging");
    if (discharging && b->capacity <= 15) {
        if (!W.bat_notified) {
            char msg[96];
            W.bat_notified = TRUE;
            snprintf(msg, sizeof msg, _("Charge level: %d%%"), b->capacity);
            RUN(NULL, NULL, "notify-send", "-u", "critical", _("Battery low"), msg);
        }
    } else if (!discharging || b->capacity > 20) {
        W.bat_notified = FALSE;
    }
}

static void profile_mark(const char *cur) {
    for (int i = 0; i < 3; i++) {
        GtkWidget *b = W.ps.prof_btn[i];
        if (!b) continue;
        GtkStyleContext *c = gtk_widget_get_style_context(b);
        if (cur && !strcmp(cur, PROFILES[i])) gtk_style_context_add_class(c, "active");
        else                                  gtk_style_context_remove_class(c, "active");
    }
}

static void prof_get_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    if (st != 0) return;
    char *s = g_strstrip(g_strdup(out));
    profile_mark(s);
    g_free(s);
}

static void prof_set_done(int st UNUSED, const char *o UNUSED, const char *e UNUSED, gpointer d UNUSED) {
    RUN(prof_get_done, NULL, "powerprofilesctl", "get");
}

static void on_profile_clicked(GtkWidget *b UNUSED, gpointer d) {
    RUN(prof_set_done, NULL, "powerprofilesctl", "set", (const char *)d);
}

static void grid_row(GtkWidget *grid, int row, const char *k, const char *v) {
    GtkWidget *kl = gtk_label_new(k), *vl = gtk_label_new(v);
    gtk_widget_set_halign(kl, GTK_ALIGN_START);
    gtk_widget_set_halign(vl, GTK_ALIGN_END);
    gtk_widget_set_hexpand(vl, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(kl), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), kl, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), vl, 1, row, 1, 1);
}

static void show_battery_popup(GtkWidget *btn, gpointer d UNUSED) {
    BatInfo b;
    read_battery(&b);

    GtkWidget *box = popup_open(btn, POPUP_BATTERY, 260);
    if (!box) return;

    if (!b.found) {
        GtkWidget *l = gtk_label_new(_("No battery detected"));
        gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    } else {
        char t[64];
        snprintf(t, sizeof t, "%d%%", b.capacity);
        GtkWidget *big = gtk_label_new(t);
        gtk_style_context_add_class(gtk_widget_get_style_context(big), "big");
        gtk_widget_set_halign(big, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(box), big, FALSE, FALSE, 0);

        GtkWidget *grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
        int row = 0;
        grid_row(grid, row++, _("Status"), bat_status_label(b.status));
        if (b.has_time) {
            int m = (int)(b.hours * 60.0 + 0.5);
            snprintf(t, sizeof t, _("%d h %02d min"), m / 60, m % 60);
            grid_row(grid, row++, !strcmp(b.status, "Charging") ? _("Until full") : _("Time left"), t);
        }
        grid_row(grid, row++, _("Power source"), b.ac ? _("AC adapter") : _("Battery"));
        if (b.health) {
            snprintf(t, sizeof t, "%d%%", b.health);
            grid_row(grid, row++, _("Health"), t);
        }
        if (b.cycles) {
            snprintf(t, sizeof t, "%d", b.cycles);
            grid_row(grid, row++, _("Cycles"), t);
        }
        gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    }

    char *pp = g_find_program_in_path("powerprofilesctl");
    if (pp) {
        g_free(pp);
        gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 2);
        GtkWidget *l = gtk_label_new(_("Power profile"));
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
        gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);

        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
        for (int i = 0; i < 3; i++) {
            GtkWidget *pb = gtk_button_new_with_label(_(PROFILE_LABELS[i]));
            W.ps.prof_btn[i] = pb;
            g_signal_connect(pb, "clicked", G_CALLBACK(on_profile_clicked), (gpointer)PROFILES[i]);
            gtk_box_pack_start(GTK_BOX(row), pb, TRUE, TRUE, 0);
        }
        gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
        RUN(prof_get_done, NULL, "powerprofilesctl", "get");
    }

    gtk_widget_show_all(W.popup);
}

/* ====================================================================== */
/*  NETWORK — indicator (nmcli)                                           */
/* ====================================================================== */

static void network_state_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    const char *icon = ICON_NET_OFF;
    char tip[192];
    g_strlcpy(tip, _("Not connected"), sizeof tip);

    if (st == 0) {
        gboolean eth = FALSE, busy = FALSE;
        char *wifi_name = NULL;
        char **lines = g_strsplit(out, "\n", -1);
        for (char **l = lines; *l; l++) {
            if (!**l) continue;
            char **f = split_terse(*l, 3);          /* TYPE:STATE:CONNECTION */
            if (f[0] && f[1] && f[2]) {
                if (g_str_has_prefix(f[1], "connected")) {
                    if (!strcmp(f[0], "wifi")) {
                        if (!wifi_name) wifi_name = g_strdup(f[2]);
                    } else if (!strcmp(f[0], "ethernet")) {
                        eth = TRUE;
                    }
                } else if (g_str_has_prefix(f[1], "connecting")) {
                    busy = TRUE;
                }
            }
            g_strfreev(f);
        }
        g_strfreev(lines);

        if (wifi_name) {
            icon = ICON_NET_WIFI;
            snprintf(tip, sizeof tip, _("Wi-Fi: %s"), wifi_name);
        } else if (eth) {
            icon = ICON_NET_ETH;
            g_strlcpy(tip, _("Ethernet"), sizeof tip);
        } else if (busy) {
            icon = ICON_NET_BUSY;
            g_strlcpy(tip, _("Connecting…"), sizeof tip);
        }
        g_free(wifi_name);
    }
    svg_set(W.network_icon, icon);
    icon_tip(W.network_icon, tip);
}

static void network_refresh(void) {
    RUN(network_state_done, NULL, "nmcli", "-t", "-f", "TYPE,STATE,CONNECTION", "device", "status");
}

/* ====================================================================== */
/*  NETWORK — Wi-Fi popup                                                 */
/* ====================================================================== */

typedef struct {
    char    *ssid, *sec;
    int      signal;
    gboolean active;
} WifiNet;

typedef struct {
    char    *ssid;
    gboolean secure, had_pw;
} ConnCtx;

static void wifi_net_free(gpointer p) {
    WifiNet *n = p;
    g_free(n->ssid);
    g_free(n->sec);
    g_free(n);
}

static gint wifi_cmp(gconstpointer a, gconstpointer b) {
    const WifiNet *x = *(WifiNet *const *)a, *y = *(WifiNet *const *)b;
    if (x->active != y->active) return x->active ? -1 : 1;
    return y->signal - x->signal;
}

static void wifi_set_status(const char *msg) {
    if (W.ps.wifi_status) gtk_label_set_text(GTK_LABEL(W.ps.wifi_status), msg);
}

static void wifi_refresh_list(gboolean rescan);

static void on_wifi_row_clicked(GtkWidget *b, gpointer d);

static void wifi_add_row(const WifiNet *n) {
    gboolean secure = n->sec[0] && strcmp(n->sec, "--");
    char info[64];
    snprintf(info, sizeof info, "%d%%  %s", n->signal, secure ? n->sec : _("open"));

    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);

    char *name = g_strdup_printf("%s%s", n->active ? "● " : "", n->ssid);
    GtkWidget *l1 = gtk_label_new(name);
    g_free(name);
    gtk_widget_set_halign(l1, GTK_ALIGN_START);
    gtk_widget_set_hexpand(l1, TRUE);
    gtk_label_set_xalign(GTK_LABEL(l1), 0);
    gtk_label_set_ellipsize(GTK_LABEL(l1), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(l1), 24);

    GtkWidget *l2 = gtk_label_new(info);
    gtk_style_context_add_class(gtk_widget_get_style_context(l2), "dim-label");

    gtk_box_pack_start(GTK_BOX(hb), l1, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hb), l2, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(btn), hb);

    g_object_set_data_full(G_OBJECT(btn), "ssid", g_strdup(n->ssid), g_free);
    g_object_set_data(G_OBJECT(btn), "secure", GINT_TO_POINTER(secure));
    g_object_set_data(G_OBJECT(btn), "active", GINT_TO_POINTER(n->active));
    g_signal_connect(btn, "clicked", G_CALLBACK(on_wifi_row_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(W.ps.wifi_list), btn, FALSE, FALSE, 0);
}

static void wifi_list_done(int st, const char *out, const char *err, gpointer d UNUSED) {
    PopupState *ps = &W.ps;
    if (!ps->wifi_list) return;
    clear_container(ps->wifi_list);

    if (st != 0) {
        gboolean on = ps->wifi_switch && gtk_switch_get_active(GTK_SWITCH(ps->wifi_switch));
        char *msg = on ? first_line(err) : g_strdup(_("Wi-Fi is off"));
        wifi_set_status(msg[0] ? msg : _("Could not list networks"));
        g_free(msg);
        return;
    }

    GPtrArray *nets = g_ptr_array_new_with_free_func(wifi_net_free);
    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines; *l; l++) {
        if (!**l) continue;
        char **f = split_terse(*l, 4);              /* IN-USE:SSID:SIGNAL:SECURITY */
        if (f[0] && f[1] && f[2] && f[3] && *f[1]) {
            int sig = atoi(f[2]);
            gboolean act = f[0][0] == '*';
            WifiNet *dup = NULL;
            for (guint i = 0; i < nets->len; i++) {
                WifiNet *n = g_ptr_array_index(nets, i);
                if (!strcmp(n->ssid, f[1])) { dup = n; break; }
            }
            if (dup) {                              /* same SSID on several APs */
                if (sig > dup->signal) dup->signal = sig;
                if (act) dup->active = TRUE;
            } else {
                WifiNet *n = g_new0(WifiNet, 1);
                n->ssid = g_strdup(f[1]);
                n->sec = g_strdup(f[3]);
                n->signal = sig;
                n->active = act;
                g_ptr_array_add(nets, n);
            }
        }
        g_strfreev(f);
    }
    g_strfreev(lines);

    g_ptr_array_sort(nets, wifi_cmp);
    for (guint i = 0; i < nets->len; i++) wifi_add_row(g_ptr_array_index(nets, i));

    if (nets->len) {
        char msg[96];
        snprintf(msg, sizeof msg, _("Networks found: %u"), nets->len);
        wifi_set_status(msg);
    } else {
        wifi_set_status(_("No networks found"));
    }
    g_ptr_array_free(nets, TRUE);
    gtk_widget_show_all(ps->wifi_list);
}

static void wifi_refresh_list(gboolean rescan) {
    wifi_set_status(rescan ? _("Scanning…") : _("Loading…"));
    RUN(wifi_list_done, NULL, "nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY",
        "device", "wifi", "list", "--rescan", rescan ? "yes" : "auto");
}

static void wifi_ask_password(const char *ssid, const char *msg) {
    PopupState *ps = &W.ps;
    if (!ps->pass_box) return;
    g_free(ps->pending_ssid);
    ps->pending_ssid = g_strdup(ssid);
    char *t = g_strdup_printf("%s \"%s\"", msg, ssid);
    gtk_label_set_text(GTK_LABEL(ps->pass_label), t);
    g_free(t);
    gtk_entry_set_text(GTK_ENTRY(ps->pass_entry), "");
    gtk_widget_show_all(ps->pass_box);
    gtk_widget_grab_focus(ps->pass_entry);
}

static void wifi_connect_done(int st, const char *out UNUSED, const char *err, gpointer d) {
    ConnCtx *c = d;
    PopupState *ps = &W.ps;

    if (st != 0 && c->had_pw)       /* drop the half-created profile with the bad password */
        RUN(NULL, NULL, "nmcli", "connection", "delete", "id", c->ssid);

    if (ps->wifi_scroll) gtk_widget_set_sensitive(ps->wifi_scroll, TRUE);

    if (st == 0) {
        network_refresh();
        if (ps->wifi_list) {
            if (ps->pass_box) gtk_widget_hide(ps->pass_box);
            char *m = g_strdup_printf(_("Connected to %s"), c->ssid);
            wifi_set_status(m);
            g_free(m);
            wifi_refresh_list(FALSE);
        }
    } else if (ps->wifi_list) {
        if (c->secure) {
            wifi_ask_password(c->ssid, c->had_pw ? _("Wrong password? Try again for")
                                                 : _("Password for"));
            wifi_set_status(c->had_pw ? _("Connection failed") : _("Password required"));
        } else {
            char *m = first_line(err);
            wifi_set_status(m[0] ? m : _("Connection failed"));
            g_free(m);
        }
    }
    network_refresh();
    g_free(c->ssid);
    g_free(c);
}

static void wifi_connect(const char *ssid, gboolean secure, const char *pw) {
    PopupState *ps = &W.ps;
    if (ssid[0] == '-') {           /* would be parsed as an nmcli option */
        wifi_set_status(_("Unsupported network name"));
        return;
    }
    char *m = g_strdup_printf(_("Connecting to %s…"), ssid);
    wifi_set_status(m);
    g_free(m);
    if (ps->wifi_scroll) gtk_widget_set_sensitive(ps->wifi_scroll, FALSE);

    ConnCtx *c = g_new0(ConnCtx, 1);
    c->ssid = g_strdup(ssid);
    c->secure = secure;
    c->had_pw = pw != NULL;
    /* NOTE: the password is briefly visible in the process list (argv). */
    if (pw) RUN(wifi_connect_done, c, "nmcli", "-w", "25", "device", "wifi", "connect", ssid, "password", pw);
    else    RUN(wifi_connect_done, c, "nmcli", "-w", "25", "device", "wifi", "connect", ssid);
}

static void after_disconnect(int s UNUSED, const char *o UNUSED, const char *e UNUSED, gpointer d UNUSED) {
    network_refresh();
    if (W.ps.wifi_list) wifi_refresh_list(FALSE);
}

static void on_wifi_row_clicked(GtkWidget *b, gpointer d UNUSED) {
    const char *ssid = g_object_get_data(G_OBJECT(b), "ssid");
    gboolean secure = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "secure"));
    gboolean active = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "active"));
    if (!ssid) return;
    if (active) {
        wifi_set_status(_("Disconnecting…"));
        RUN(after_disconnect, NULL, "nmcli", "connection", "down", "id", ssid);
    } else {
        wifi_connect(ssid, secure, NULL);
    }
}

static void on_pass_connect(GtkWidget *w UNUSED, gpointer d UNUSED) {
    PopupState *ps = &W.ps;
    if (!ps->pass_entry || !ps->pending_ssid) return;
    const char *txt = gtk_entry_get_text(GTK_ENTRY(ps->pass_entry));
    if (!*txt) return;
    char *pw = g_strdup(txt);
    char *ssid = g_strdup(ps->pending_ssid);
    gtk_entry_set_text(GTK_ENTRY(ps->pass_entry), "");
    gtk_widget_hide(ps->pass_box);
    wifi_connect(ssid, TRUE, pw);
    g_free(pw);
    g_free(ssid);
}

static void on_pass_cancel(GtkWidget *w UNUSED, gpointer d UNUSED) {
    if (W.ps.pass_box) gtk_widget_hide(W.ps.pass_box);
    wifi_set_status("");
}

static void on_wifi_rescan(GtkWidget *w UNUSED, gpointer d UNUSED) {
    wifi_refresh_list(TRUE);
}

static void radio_state_done(int st, const char *out, const char *err UNUSED, gpointer d UNUSED) {
    if (!W.ps.wifi_switch || st != 0) return;
    gboolean on = g_str_has_prefix(out, "enabled");
    W.ps.wifi_updating = TRUE;
    gtk_switch_set_active(GTK_SWITCH(W.ps.wifi_switch), on);
    W.ps.wifi_updating = FALSE;
    if (!on && W.ps.wifi_list) {
        clear_container(W.ps.wifi_list);
        wifi_set_status(_("Wi-Fi is off"));
    }
}

static gboolean delayed_wifi_refresh(gpointer d UNUSED) {
    if (W.ps.wifi_list) wifi_refresh_list(FALSE);
    return G_SOURCE_REMOVE;
}

static void after_radio(int s UNUSED, const char *o UNUSED, const char *e UNUSED, gpointer d UNUSED) {
    network_refresh();
    if (W.ps.wifi_list) g_timeout_add(1500, delayed_wifi_refresh, NULL);
}

static void on_wifi_switch(GObject *sw, GParamSpec *p UNUSED, gpointer d UNUSED) {
    if (W.ps.wifi_updating) return;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(sw));
    if (!on && W.ps.wifi_list) {
        clear_container(W.ps.wifi_list);
        wifi_set_status(_("Wi-Fi is off"));
    }
    RUN(after_radio, NULL, "nmcli", "radio", "wifi", on ? "on" : "off");
}

static void show_network_popup(GtkWidget *btn, gpointer d UNUSED) {
    GtkWidget *box = popup_open(btn, POPUP_NETWORK, 340);
    if (!box) return;
    PopupState *ps = &W.ps;

    /* header: title, rescan, on/off switch */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *title = gtk_label_new("Wi-Fi");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_hexpand(title, TRUE);
    GtkWidget *rescan = gtk_button_new_with_label(_("Rescan"));
    g_signal_connect(rescan, "clicked", G_CALLBACK(on_wifi_rescan), NULL);
    ps->wifi_switch = gtk_switch_new();
    gtk_widget_set_valign(ps->wifi_switch, GTK_ALIGN_CENTER);
    g_signal_connect(ps->wifi_switch, "notify::active", G_CALLBACK(on_wifi_switch), NULL);
    gtk_box_pack_start(GTK_BOX(hdr), title, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), rescan, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hdr), ps->wifi_switch, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 0);

    ps->wifi_status = gtk_label_new(_("Loading…"));
    gtk_widget_set_halign(ps->wifi_status, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(ps->wifi_status), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(ps->wifi_status), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), ps->wifi_status, FALSE, FALSE, 0);

    /* network list */
    ps->wifi_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ps->wifi_scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(ps->wifi_scroll), 60);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(ps->wifi_scroll), 280);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(ps->wifi_scroll), TRUE);
    ps->wifi_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_container_add(GTK_CONTAINER(ps->wifi_scroll), ps->wifi_list);
    gtk_box_pack_start(GTK_BOX(box), ps->wifi_scroll, TRUE, TRUE, 0);

    /* inline password prompt (hidden until needed) */
    ps->pass_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_no_show_all(ps->pass_box, TRUE);
    ps->pass_label = gtk_label_new("");
    gtk_widget_set_halign(ps->pass_label, GTK_ALIGN_START);
    gtk_label_set_ellipsize(GTK_LABEL(ps->pass_label), PANGO_ELLIPSIZE_END);
    ps->pass_entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(ps->pass_entry), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(ps->pass_entry), GTK_INPUT_PURPOSE_PASSWORD);
    g_signal_connect(ps->pass_entry, "activate", G_CALLBACK(on_pass_connect), NULL);
    GtkWidget *brow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *bc = gtk_button_new_with_label(_("Connect"));
    GtkWidget *bx = gtk_button_new_with_label(_("Cancel"));
    g_signal_connect(bc, "clicked", G_CALLBACK(on_pass_connect), NULL);
    g_signal_connect(bx, "clicked", G_CALLBACK(on_pass_cancel), NULL);
    gtk_box_pack_end(GTK_BOX(brow), bc, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(brow), bx, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ps->pass_box), ps->pass_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ps->pass_box), ps->pass_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ps->pass_box), brow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), ps->pass_box, FALSE, FALSE, 0);

    gtk_widget_show_all(W.popup);

    RUN(radio_state_done, NULL, "nmcli", "radio", "wifi");
    wifi_refresh_list(FALSE);
}

/* ====================================================================== */
/*  CALENDAR POPUP                                                        */
/* ====================================================================== */

static void show_calendar_popup(GtkWidget *btn, gpointer d UNUSED) {
    GtkWidget *box = popup_open(btn, POPUP_CALENDAR, -1);
    if (!box) return;

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char s[128];
    strftime(s, sizeof s, "%A, %d %B %Y", &tmv);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(s), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_calendar_new(), TRUE, TRUE, 0);
    gtk_widget_show_all(W.popup);
}

/* ====================================================================== */
/*  TASK LIST (wlrctl)                                                    */
/* ====================================================================== */

static void on_window_clicked(GtkWidget *b, gpointer d UNUSED) {
    const char *id = g_object_get_data(G_OBJECT(b), "app-id");
    if (id) RUN(NULL, NULL, "env", wlr_env, "wlrctl", "window", "focus", id);
}

/* app_id -> icon. Tries the app's .desktop file (by name, lowercase name,
 * StartupWMClass), then the icon theme by name, then a generic fallback. */
static GtkWidget *window_icon(const char *app_id) {
    char *lower = g_ascii_strdown(app_id, -1);
    GDesktopAppInfo *info = NULL;
    char *tmp;

    tmp = g_strconcat(app_id, ".desktop", NULL);
    info = g_desktop_app_info_new(tmp);
    g_free(tmp);
    if (!info) {
        tmp = g_strconcat(lower, ".desktop", NULL);
        info = g_desktop_app_info_new(tmp);
        g_free(tmp);
    }
    if (!info) {
        GList *all = g_app_info_get_all();
        for (GList *l = all; l && !info; l = l->next) {
            if (!G_IS_DESKTOP_APP_INFO(l->data)) continue;
            GDesktopAppInfo *d = G_DESKTOP_APP_INFO(l->data);
            const char *wm = g_desktop_app_info_get_startup_wm_class(d);
            if (wm && !g_ascii_strcasecmp(wm, app_id)) info = g_object_ref(d);
        }
        g_list_free_full(all, g_object_unref);
    }

    GtkWidget *img = NULL;
    if (info) {
        GIcon *gicon = g_app_info_get_icon(G_APP_INFO(info));
        if (gicon) img = gtk_image_new_from_gicon(gicon, GTK_ICON_SIZE_MENU);
        g_object_unref(info);
    }
    if (!img) {
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        const char *name = gtk_icon_theme_has_icon(theme, app_id) ? app_id
                         : gtk_icon_theme_has_icon(theme, lower)  ? lower
                         : gtk_icon_theme_has_icon(theme, "application-x-executable")
                               ? "application-x-executable" : "image-missing";
        img = gtk_image_new_from_icon_name(name, GTK_ICON_SIZE_MENU);
    }
    gtk_image_set_pixel_size(GTK_IMAGE(img), 16);
    g_free(lower);
    return img;
}

static void windows_done(int st, const char *out, const char *err, gpointer d UNUSED) {
    static gboolean warned = FALSE;
    W.windows_busy = FALSE;
    if (st != 0) {
        if (!warned && err && *err) {       /* show the reason once, not every second */
            g_printerr("wlrctl (%s): %s\n", wlr_env, err);
            warned = TRUE;
        }
        out = "";
    }
    if (W.last_windows && !strcmp(W.last_windows, out)) return;   /* nothing changed */
    g_free(W.last_windows);
    W.last_windows = g_strdup(out);

    clear_container(W.task_list);
    int count = 0;

    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines; *l; l++) {
        char *line = *l;
        if (!*line || strstr(line, "NedePanel") || strstr(line, "nedepanel")) continue;
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        const char *app_id = line;
        const char *title = colon + 1;
        while (*title == ' ') title++;

        GtkWidget *btn = gtk_button_new();
        gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
        gtk_widget_set_name(btn, "task-button");
        gtk_widget_set_tooltip_text(btn, title);

        gtk_container_add(GTK_CONTAINER(btn), window_icon(app_id));

        g_object_set_data_full(G_OBJECT(btn), "app-id", g_strdup(app_id), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_window_clicked), NULL);
        gtk_box_pack_start(GTK_BOX(W.task_list), btn, FALSE, FALSE, 2);
        gtk_widget_show_all(btn);
        count++;
    }
    g_strfreev(lines);

    if (count == 0) {
        GtkWidget *label = gtk_label_new("");
        gtk_widget_set_name(label, "task-empty");
        gtk_box_pack_start(GTK_BOX(W.task_list), label, FALSE, FALSE, 4);
        gtk_widget_show_all(label);
    }
}

static gboolean update_windows_cb(gpointer d UNUSED) {
    if (W.windows_busy) return G_SOURCE_CONTINUE;      /* previous call still running */
    W.windows_busy = TRUE;
    RUN(windows_done, NULL, "env", wlr_env, "wlrctl", "window", "list");
    return G_SOURCE_CONTINUE;
}

/* ====================================================================== */
/*  TIMERS                                                                */
/* ====================================================================== */

static gboolean update_time(gpointer d UNUSED) {
    time_t raw = time(NULL);
    struct tm tmv;
    char s[64];
    localtime_r(&raw, &tmv);
    const char *fmt = cfg.clock_24h ? (cfg.clock_seconds ? "%H:%M:%S" : "%H:%M")
                                    : (cfg.clock_seconds ? "%I:%M:%S %p" : "%I:%M %p");
    char tf[48];
    if (cfg.clock_date) g_snprintf(tf, sizeof tf, "%%a %%d %%b  %s", fmt);
    else                g_strlcpy(tf, fmt, sizeof tf);
    strftime(s, sizeof s, tf, &tmv);
    gtk_label_set_text(GTK_LABEL(W.time_label), s);
    return G_SOURCE_CONTINUE;
}

static gboolean update_indicators(gpointer d UNUSED) {
    if (cfg.show_battery) {
        BatInfo b;
        read_battery(&b);
        battery_label_update(&b);
        battery_check_low(&b);
    }
    if (cfg.show_network) network_refresh();
    if (cfg.show_volume)  volume_refresh();
    return G_SOURCE_CONTINUE;
}

/* ====================================================================== */
/*  CSS                                                                   */
/* ====================================================================== */

static const char *CSS =
    "window, button, label { font-family: inherit; font-size: inherit; }"
    "window {"
    "   background-color: @theme_bg_color;"
    "   border-top: 1px solid alpha(@theme_fg_color, 0.1);"
    "}"
    "button {"
    "   background-color: transparent; color: @theme_fg_color;"
    "   border: none; padding: 2px 4px; border-radius: 0;"
    "}"
    "button:hover { background-color: alpha(@theme_fg_color, 0.05); }"
    "#start-button { font-size: 14px; padding: 1px 8px; min-width: 24px; }"
    "#task-button { padding: 1px 6px; border-radius: 4px; min-height: 20px; min-width: 20px; }"
    "#task-button:hover { background-color: alpha(@theme_fg_color, 0.08); }"
    "#indicator-button { padding: 1px 4px; font-size: 11px; min-width: 20px; }"
    "#indicator-button:hover { background-color: alpha(@theme_fg_color, 0.08); }"
    "#time-button { padding: 2px 6px; font-size: 12px; border-radius: 4px; }"
    "#time-button:hover { background-color: alpha(@theme_fg_color, 0.05); }"
    "label { color: @theme_fg_color; font-size: 11px; }"

    /* popups (scoped, so they don't leak into the panel) */
    "window.popup {"
    "   background-color: @theme_bg_color;"
    "   border: 1px solid alpha(@theme_fg_color, 0.2);"
    "   border-radius: 12px;"
    "}"
    "window.popup label { font-size: 13px; }"
    "window.popup label.dim-label { opacity: 0.6; font-size: 12px; }"
    "window.popup label.big { font-size: 30px; font-weight: bold; opacity: 1; }"
    "window.popup button { padding: 4px 8px; border-radius: 6px; }"
    "window.popup button:hover { background-color: alpha(@theme_fg_color, 0.1); }"
    "window.popup button.active { background-color: alpha(@theme_fg_color, 0.2); }"
    "window.popup scale { background-color: alpha(@theme_fg_color, 0.1); border-radius: 4px; }"
    "window.popup calendar { background-color: @theme_base_color; color: @theme_fg_color; }"
    "window.popup calendar.header { background-color: @theme_bg_color; color: @theme_selected_bg_color; }"
    "window.popup calendar:selected { background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; }";

static void apply_css(void) {
    GtkCssProvider *provider = gtk_css_provider_new();
    GError *error = NULL;
    gtk_css_provider_load_from_data(provider, CSS, -1, &error);
    if (error) {
        g_printerr("CSS Error: %s\n", error->message);
        g_error_free(error);
    }
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);          /* the screen keeps its own reference; loaded once */

    /* settings-dependent part: font size follows the height, border faces the screen */
    int fs = CLAMP(11 + (cfg.height - 28) / 6, 11, 17);
    char *extra = g_strdup_printf(
        "label { font-size: %dpx; }"
        "#time-button { font-size: %dpx; }"
        "#indicator-button { font-size: %dpx; }"
        "%s",
        fs, fs + 1, fs,
        panel_at_top()
            ? "window { border-top: none; border-bottom: 1px solid alpha(@theme_fg_color, 0.1); }"
              "window.popup { border: 1px solid alpha(@theme_fg_color, 0.2); }"
              "window.popup label { font-size: 13px; }"
              "window.popup label.dim-label { font-size: 12px; }"
              "window.popup label.big { font-size: 30px; }"
            : "window.popup label { font-size: 13px; }"
              "window.popup label.dim-label { font-size: 12px; }"
              "window.popup label.big { font-size: 30px; }");
    GtkCssProvider *p2 = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p2, extra, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(p2),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_unref(p2);
    g_free(extra);
}

/* ====================================================================== */
/*  MAIN                                                                  */
/* ====================================================================== */

static void on_start_clicked(GtkWidget *b UNUSED, gpointer d UNUSED) {
    GError *e = NULL;
    if (!g_spawn_command_line_async("nedelauncher", &e)) {
        g_printerr("nedelauncher: %s\n", e->message);
        g_error_free(e);
    }
}

static GtkWidget *make_indicator(GtkWidget *right_box, GtkWidget **icon_out, GCallback on_click) {
    GtkWidget *btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_name(btn, "indicator-button");
    GtkWidget *img = gtk_image_new();
    gtk_container_add(GTK_CONTAINER(btn), img);
    g_signal_connect(btn, "clicked", on_click, NULL);
    gtk_box_pack_start(GTK_BOX(right_box), btn, FALSE, FALSE, 0);
    *icon_out = img;
    return btn;
}

int main(int argc, char **argv) {
    nede_i18n_init();           /* language from ~/.config/nede/nede.conf */
    gtk_disable_setlocale();    /* nede_i18n_init() already called setlocale() */
    gtk_init(&argc, &argv);

    GKeyFile *kf = nede_config_load();
    nede_panel_config_load(kf, &cfg);
    g_key_file_free(kf);
    icon_px = CLAMP(cfg.height - 12, 16, 28);
    apply_css();

    const char *wl = g_getenv("NEDEPANEL_WL_DISPLAY");
    wlr_env = g_strdup_printf("WAYLAND_DISPLAY=%s", wl && *wl ? wl : "wayland-0");

    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    W.panel = window;
    gtk_window_set_title(GTK_WINDOW(window), "NedePanel");
    gtk_window_set_default_size(GTK_WINDOW(window), 800, PANEL_HEIGHT);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_widget_set_size_request(window, -1, PANEL_HEIGHT);
    g_signal_connect(window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    gtk_layer_init_for_window(GTK_WINDOW(window));
    gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor(GTK_WINDOW(window),
                         panel_at_top() ? GTK_LAYER_SHELL_EDGE_TOP : GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(window), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(window), PANEL_HEIGHT);
    gtk_layer_set_namespace(GTK_WINDOW(window), "panel");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(box, GTK_ALIGN_FILL);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_container_set_border_width(GTK_CONTAINER(box), 2);

    /* left: launcher button */
    GtkWidget *start = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(start), GTK_RELIEF_NONE);
    gtk_widget_set_name(start, "start-button");
    GtkWidget *start_img = gtk_image_new();
    gtk_container_add(GTK_CONTAINER(start), start_img);
    svg_set(start_img, ICON_START);
    gtk_widget_set_tooltip_text(start, _("Applications"));
    g_signal_connect(start, "clicked", G_CALLBACK(on_start_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(box), start, FALSE, FALSE, 0);

    /* middle: task list */
    W.task_list = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_halign(W.task_list, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand(W.task_list, TRUE);
    gtk_box_pack_start(GTK_BOX(box), W.task_list, TRUE, TRUE, 0);

    /* right: indicators + clock */
    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_box_pack_end(GTK_BOX(box), right, FALSE, FALSE, 0);

    GtkWidget *vol_btn = make_indicator(right, &W.volume_icon, G_CALLBACK(show_volume_popup));
    GtkWidget *bat_btn, *net_btn;
    gtk_widget_add_events(vol_btn, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(vol_btn, "scroll-event", G_CALLBACK(on_volume_scroll), NULL);
    g_signal_connect(vol_btn, "button-press-event", G_CALLBACK(on_volume_press), NULL);

    bat_btn = make_indicator(right, &W.battery_icon, G_CALLBACK(show_battery_popup));
    net_btn = make_indicator(right, &W.network_icon, G_CALLBACK(show_network_popup));
    /* hidden indicators are created anyway (the update code writes to them) but never shown */
    GtkWidget *ind[3] = { vol_btn, bat_btn, net_btn };
    gboolean want[3] = { cfg.show_volume, cfg.show_battery, cfg.show_network };
    for (int i = 0; i < 3; i++) gtk_widget_set_no_show_all(ind[i], !want[i]);
    volume_ui_update();                       /* placeholders until the first refresh */
    svg_set(W.network_icon, ICON_NET_OFF);

    GtkWidget *time_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(time_btn), GTK_RELIEF_NONE);
    gtk_widget_set_name(time_btn, "time-button");
    W.time_label = gtk_label_new("--:--");
    gtk_container_add(GTK_CONTAINER(time_btn), W.time_label);
    g_signal_connect(time_btn, "clicked", G_CALLBACK(show_calendar_popup), NULL);
    gtk_box_pack_start(GTK_BOX(right), time_btn, FALSE, FALSE, 4);

    gtk_container_add(GTK_CONTAINER(window), box);

    /* timers + first refresh */
    g_timeout_add_seconds(1, update_time, NULL);
    g_timeout_add_seconds(1, update_windows_cb, NULL);
    g_timeout_add_seconds(5, update_indicators, NULL);
    update_time(NULL);
    update_windows_cb(NULL);
    update_indicators(NULL);

    gtk_widget_show_all(window);
    gtk_main();

    g_free(W.last_windows);
    g_free(wlr_env);
    nede_panel_config_clear(&cfg);
    return 0;
}
