/*
 * netpages.h — the Wi-Fi, Bluetooth and Sound pages of NeDE Settings.
 *
 * Included by settings.c after the App struct and the small UI helpers
 * (new_grid, add_row, section_label, note_label, make_page). All the work is
 * done by backend.h; this file is only widgets and wiring.
 *
 * These pages act immediately (there is no Apply): a switch or button runs
 * the command and the page refreshes itself afterwards.
 */

#ifndef NEDE_NETPAGES_H
#define NEDE_NETPAGES_H

#include "backend.h"

static void clear_children(GtkWidget *container) {
    GList *l = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList *i = l; i; i = i->next) gtk_widget_destroy(GTK_WIDGET(i->data));
    g_list_free(l);
}

static GtkWidget *info_label(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

static GtkWidget *status_label(void) {
    GtkWidget *l = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

static GtkWidget *bold_label(const char *text, gboolean bold) {
    GtkWidget *l = gtk_label_new(NULL);
    char *esc = g_markup_escape_text(text, -1);
    char *m = bold ? g_strdup_printf("<b>%s</b>", esc) : g_strdup(esc);
    gtk_label_set_markup(GTK_LABEL(l), m);
    g_free(m); g_free(esc);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 34);
    return l;
}

/* ================================================================== */
/*  Wi-Fi                                                             */
/* ================================================================== */

static struct {
    GtkWidget *radio, *status, *list, *rescan, *spin;
    gboolean busy, loading, keep;      /* keep: an action result is on screen, don't overwrite it */
} WF;

typedef struct { char *ssid; gboolean secure, saved, active; } WifiRow;

static void wifi_row_free(gpointer p) {
    WifiRow *r = p;
    g_free(r->ssid);
    g_free(r);
}

typedef enum { WF_CONNECT, WF_DISCONNECT, WF_FORGET, WF_RADIO } WifiKind;
typedef struct { WifiKind kind; char *ssid; gboolean cleanup_on_fail; } WifiCtx;

static void wifi_refresh(gboolean rescan);
static void on_wifi_connect(GtkButton *b, gpointer d);
static void on_wifi_disconnect(GtkButton *b, gpointer d);
static void on_wifi_forget(GtkButton *b, gpointer d);

static void wifi_set_busy(gboolean busy) {
    WF.busy = busy;
    gtk_widget_set_sensitive(WF.rescan, !busy);
    if (busy) gtk_spinner_start(GTK_SPINNER(WF.spin));
    else      gtk_spinner_stop(GTK_SPINNER(WF.spin));
    gtk_widget_set_visible(WF.spin, busy);
}

static void wifi_fill_list(GPtrArray *nets) {
    clear_children(WF.list);
    guint shown = nets ? MIN(nets->len, 40u) : 0;
    if (shown == 0) {
        gtk_box_pack_start(GTK_BOX(WF.list), info_label(_("No networks found")), FALSE, FALSE, 0);
    }
    for (guint i = 0; i < shown; i++) {
        NbWifi *n = g_ptr_array_index(nets, i);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_top(row, 4);
        gtk_widget_set_margin_bottom(row, 4);

        WifiRow *wr = g_new0(WifiRow, 1);
        wr->ssid = g_strdup(n->ssid);
        wr->secure = n->secure; wr->saved = n->saved; wr->active = n->active;
        g_object_set_data_full(G_OBJECT(row), "wifi", wr, wifi_row_free);

        GtkWidget *name = bold_label(n->ssid, n->active);
        gtk_widget_set_hexpand(name, TRUE);
        char *info = g_strdup_printf("%d%%  %s", n->signal, n->secure ? n->security : _("open"));
        GtkWidget *il = info_label(info);
        g_free(info);
        gtk_box_pack_start(GTK_BOX(row), name, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(row), il, FALSE, FALSE, 0);

        GtkWidget *b1 = gtk_button_new_with_label(n->active ? _("Disconnect") : _("Connect"));
        g_signal_connect(b1, "clicked", G_CALLBACK(n->active ? on_wifi_disconnect : on_wifi_connect), wr);
        gtk_box_pack_end(GTK_BOX(row), b1, FALSE, FALSE, 0);
        if (n->saved) {
            GtkWidget *b2 = gtk_button_new_with_label(_("Forget"));
            g_signal_connect(b2, "clicked", G_CALLBACK(on_wifi_forget), wr);
            gtk_box_pack_end(GTK_BOX(row), b2, FALSE, FALSE, 0);
        }
        gtk_box_pack_start(GTK_BOX(WF.list), row, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(WF.list), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    }
    gtk_widget_show_all(WF.list);
}

static void wifi_refreshed(NbRes *res, guint n, gpointer user) {
    (void)user;
    wifi_set_busy(FALSE);
    gboolean keep = WF.keep;
    WF.keep = FALSE;
    guint last = n - 1;                       /* the list command is always the last one */

    if (res[0].rc == -1) {
        clear_children(WF.list);
        gtk_label_set_text(GTK_LABEL(WF.status), _("NetworkManager (nmcli) was not found."));
        gtk_widget_set_sensitive(WF.radio, FALSE);
        gtk_widget_set_sensitive(WF.rescan, FALSE);
        return;
    }
    if (res[0].rc != 0) {                     /* nmcli exists but NetworkManager does not answer */
        clear_children(WF.list);
        gtk_label_set_text(GTK_LABEL(WF.status), _("Could not list networks"));
        gtk_widget_set_sensitive(WF.radio, FALSE);
        return;
    }
    gtk_widget_set_sensitive(WF.radio, TRUE);
    char *radio = g_strstrip(g_strdup(res[0].out));
    gboolean on = g_str_has_prefix(radio, "enabled");
    g_free(radio);
    WF.loading = TRUE;
    gtk_switch_set_active(GTK_SWITCH(WF.radio), on);
    WF.loading = FALSE;

    if (!on) {
        clear_children(WF.list);
        gtk_label_set_text(GTK_LABEL(WF.status), _("Wi-Fi is off"));
        return;
    }
    if (res[last].rc != 0) {
        clear_children(WF.list);
        gtk_label_set_text(GTK_LABEL(WF.status), _("Could not list networks"));
        return;
    }
    GHashTable *saved = nb_parse_saved_wifi(res[1].out);
    GPtrArray *nets = nb_parse_wifi(res[last].out, saved);
    wifi_fill_list(nets);
    if (!keep) {
        if (nets->len) {
            char *m = g_strdup_printf(_("Networks found: %u"), nets->len);
            gtk_label_set_text(GTK_LABEL(WF.status), m);
            g_free(m);
        } else {
            gtk_label_set_text(GTK_LABEL(WF.status), "");
        }
    }
    g_ptr_array_free(nets, TRUE);
    g_hash_table_destroy(saved);
}

static void wifi_refresh(gboolean rescan) {
    if (WF.busy) return;
    wifi_set_busy(TRUE);
    if (!WF.keep) gtk_label_set_text(GTK_LABEL(WF.status), rescan ? _("Scanning…") : _("Loading…"));
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("nmcli", "radio", "wifi", NULL));
    nb_batch_add(b, nb_argv("nmcli", "-t", "-f", "NAME,TYPE", "connection", "show", NULL));
    if (rescan) {
        nb_batch_add(b, nb_argv("nmcli", "device", "wifi", "rescan", NULL));
        nb_batch_add(b, nb_argv("sleep", "3", NULL));
    }
    nb_batch_add(b, nb_argv("nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi",
                            "list", "--rescan", "no", NULL));
    nb_batch_run(b, wifi_refreshed, NULL);
}

static void wifi_action_done(NbRes *res, guint n, gpointer user) {
    (void)n;
    WifiCtx *c = user;
    gboolean ok = res[0].rc == 0;
    char *msg;
    switch (c->kind) {
    case WF_CONNECT:
        msg = ok ? g_strdup_printf(_("Connected to %s"), c->ssid) : g_strdup(_("Connection failed"));
        if (!ok && c->cleanup_on_fail) {            /* nmcli keeps a profile with the wrong password */
            NbBatch *b = nb_batch_new();
            nb_batch_add(b, nb_argv("nmcli", "connection", "delete", "id", c->ssid, NULL));
            nb_batch_run(b, NULL, NULL);
        }
        break;
    case WF_DISCONNECT: msg = g_strdup(ok ? _("Disconnected.") : _("Operation failed.")); break;
    case WF_FORGET:     msg = g_strdup(ok ? _("Network forgotten.") : _("Operation failed.")); break;
    default:            msg = g_strdup(ok ? "" : _("Operation failed.")); break;
    }
    wifi_set_busy(FALSE);
    gtk_label_set_text(GTK_LABEL(WF.status), msg);
    g_free(msg);
    g_free(c->ssid);
    g_free(c);
    WF.keep = TRUE;
    wifi_refresh(FALSE);
}

/* Runs one nmcli command; takes ownership of argv. */
static void wifi_run(WifiKind kind, const char *ssid, gboolean cleanup, char **argv, const char *busy_msg) {
    WifiCtx *c = g_new0(WifiCtx, 1);
    c->kind = kind; c->ssid = g_strdup(ssid ? ssid : ""); c->cleanup_on_fail = cleanup;
    wifi_set_busy(TRUE);
    gtk_label_set_text(GTK_LABEL(WF.status), busy_msg);
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, argv);
    nb_batch_run(b, wifi_action_done, c);
}

static void on_show_password(GtkToggleButton *t, gpointer entry) {
    gtk_entry_set_visibility(GTK_ENTRY(entry), gtk_toggle_button_get_active(t));
}

/* NULL if cancelled or empty */
static char *ask_wifi_password(const char *ssid) {
    GtkWidget *dlg = gtk_dialog_new_with_buttons(_("Wi-Fi password"), GTK_WINDOW(A.win),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        _("Cancel"), GTK_RESPONSE_CANCEL, _("Connect"), GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(area), 14);
    gtk_box_set_spacing(GTK_BOX(area), 10);

    char *msg = g_strdup_printf(_("Enter the password for %s"), ssid);
    gtk_box_pack_start(GTK_BOX(area), gtk_label_new(msg), FALSE, FALSE, 0);
    g_free(msg);

    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_widget_set_size_request(entry, 280, -1);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);

    GtkWidget *show = gtk_check_button_new_with_label(_("Show password"));
    g_signal_connect(show, "toggled", G_CALLBACK(on_show_password), entry);
    gtk_box_pack_start(GTK_BOX(area), show, FALSE, FALSE, 0);

    gtk_widget_show_all(dlg);
    gint r = gtk_dialog_run(GTK_DIALOG(dlg));
    const char *txt = gtk_entry_get_text(GTK_ENTRY(entry));
    char *pw = (r == GTK_RESPONSE_OK && *txt) ? g_strdup(txt) : NULL;
    gtk_widget_destroy(dlg);
    return pw;
}

static void on_wifi_connect(GtkButton *b, gpointer d) {
    (void)b;
    WifiRow *r = d;
    if (WF.busy) return;
    if (!nb_name_ok(r->ssid)) {
        gtk_label_set_text(GTK_LABEL(WF.status), _("Unsupported network name"));
        return;
    }
    char *busy = g_strdup_printf(_("Connecting to %s…"), r->ssid);
    if (r->saved) {
        wifi_run(WF_CONNECT, r->ssid, FALSE,
                 nb_argv("nmcli", "-w", "25", "connection", "up", "id", r->ssid, NULL), busy);
    } else if (!r->secure) {
        wifi_run(WF_CONNECT, r->ssid, TRUE,
                 nb_argv("nmcli", "-w", "25", "device", "wifi", "connect", r->ssid, NULL), busy);
    } else {
        char *pw = ask_wifi_password(r->ssid);
        if (pw) {
            /* the password is passed on the command line, like NetworkManager's own nmcli usage */
            wifi_run(WF_CONNECT, r->ssid, TRUE,
                     nb_argv("nmcli", "-w", "25", "device", "wifi", "connect", r->ssid,
                             "password", pw, NULL), busy);
            memset(pw, 0, strlen(pw));
            g_free(pw);
        }
    }
    g_free(busy);
}

static void on_wifi_disconnect(GtkButton *b, gpointer d) {
    (void)b;
    WifiRow *r = d;
    if (WF.busy || !nb_name_ok(r->ssid)) return;
    wifi_run(WF_DISCONNECT, r->ssid, FALSE,
             nb_argv("nmcli", "connection", "down", "id", r->ssid, NULL), _("Disconnecting…"));
}

static void on_wifi_forget(GtkButton *b, gpointer d) {
    (void)b;
    WifiRow *r = d;
    if (WF.busy || !nb_name_ok(r->ssid)) return;
    wifi_run(WF_FORGET, r->ssid, FALSE,
             nb_argv("nmcli", "connection", "delete", "id", r->ssid, NULL), _("Loading…"));
}

static void on_wifi_radio(GObject *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    if (WF.loading || WF.busy) return;
    gboolean on = gtk_switch_get_active(GTK_SWITCH(sw));
    wifi_run(WF_RADIO, NULL, FALSE, nb_argv("nmcli", "radio", "wifi", on ? "on" : "off", NULL), _("Loading…"));
}

static void on_wifi_rescan(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    wifi_refresh(TRUE);
}

static GtkWidget *page_wifi(void) {
    WF.radio = gtk_switch_new();
    g_signal_connect(WF.radio, "notify::active", G_CALLBACK(on_wifi_radio), NULL);
    GtkWidget *grid = new_grid();
    add_row(grid, 0, _("Wi-Fi"), WF.radio);

    WF.rescan = gtk_button_new_with_label(_("Rescan"));
    g_signal_connect(WF.rescan, "clicked", G_CALLBACK(on_wifi_rescan), NULL);
    WF.spin = gtk_spinner_new();
    gtk_widget_set_no_show_all(WF.spin, TRUE);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(tools), WF.rescan, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tools), WF.spin, FALSE, FALSE, 0);

    WF.status = status_label();
    WF.list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), tools, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), WF.status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), WF.list, FALSE, FALSE, 0);
    return make_page(_("Wi-Fi"), box);
}

/* ================================================================== */
/*  Bluetooth                                                         */
/* ================================================================== */

static struct {
    GtkWidget *power, *status, *list, *scan, *spin;
    gboolean busy, loading, keep;
} BT;

typedef struct { NbBtAction action; } BtCtx;

static void bt_refresh(int scan_secs);

static void bt_set_busy(gboolean busy) {
    BT.busy = busy;
    if (busy) gtk_spinner_start(GTK_SPINNER(BT.spin));
    else      gtk_spinner_stop(GTK_SPINNER(BT.spin));
    gtk_widget_set_visible(BT.spin, busy);
}

static void bt_action_done(NbAct *a, gpointer user) {
    BtCtx *c = user;
    const char *msg;
    switch (c->action) {
    case NB_BT_PAIR:
        msg = a->ok ? (a->partial ? _("Paired, but the device did not connect.")
                                  : _("Paired and connected."))
                    : _("Pairing failed. Devices that ask for a PIN must be paired with bluetoothctl.");
        break;
    case NB_BT_CONNECT:    msg = a->ok ? _("Connected.") : _("Connection failed"); break;
    case NB_BT_DISCONNECT: msg = a->ok ? _("Disconnected.") : _("Operation failed."); break;
    case NB_BT_REMOVE:     msg = a->ok ? _("Device removed.") : _("Operation failed."); break;
    default:               msg = a->ok ? "" : _("Operation failed."); break;
    }
    gtk_label_set_text(GTK_LABEL(BT.status), msg);
    g_free(c);
    bt_set_busy(FALSE);
    BT.keep = TRUE;
    bt_refresh(0);
}

static void bt_run(NbBtAction action, const char *mac, const char *busy_msg) {
    if (BT.busy) return;
    BtCtx *c = g_new0(BtCtx, 1);
    c->action = action;
    bt_set_busy(TRUE);
    gtk_label_set_text(GTK_LABEL(BT.status), busy_msg);
    nb_bt_action_async(action, mac, bt_action_done, c);
}

static void on_bt_button(GtkButton *b, gpointer d) {
    NbBtAction action = (NbBtAction)GPOINTER_TO_INT(d);
    const char *mac = g_object_get_data(G_OBJECT(b), "mac");
    const char *msg = action == NB_BT_PAIR ? _("Pairing…") :
                      action == NB_BT_CONNECT ? _("Connecting…") :
                      action == NB_BT_DISCONNECT ? _("Disconnecting…") : _("Removing…");
    bt_run(action, mac, msg);
}

static GtkWidget *bt_button(const char *label, NbBtAction action, const char *mac) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_object_set_data_full(G_OBJECT(b), "mac", g_strdup(mac), g_free);
    g_signal_connect(b, "clicked", G_CALLBACK(on_bt_button), GINT_TO_POINTER((int)action));
    return b;
}

static void bt_fill_list(const NbBtState *st) {
    clear_children(BT.list);
    if (st->devs->len == 0)
        gtk_box_pack_start(GTK_BOX(BT.list), info_label(_("No devices found. Put the device in pairing mode and scan.")),
                           FALSE, FALSE, 0);
    for (guint i = 0; i < st->devs->len; i++) {
        const NbBt *d = g_ptr_array_index(st->devs, i);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_top(row, 4);
        gtk_widget_set_margin_bottom(row, 4);

        GtkWidget *img = gtk_image_new_from_icon_name(*d->icon ? d->icon : "bluetooth", GTK_ICON_SIZE_LARGE_TOOLBAR);
        gtk_box_pack_start(GTK_BOX(row), img, FALSE, FALSE, 0);

        GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_box_pack_start(GTK_BOX(text), bold_label(d->name, d->connected), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(text),
            info_label(d->connected ? _("Connected") : d->paired ? _("Paired") : _("Not paired")), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), text, TRUE, TRUE, 0);

        if (d->connected)
            gtk_box_pack_end(GTK_BOX(row), bt_button(_("Disconnect"), NB_BT_DISCONNECT, d->mac), FALSE, FALSE, 0);
        else if (d->paired)
            gtk_box_pack_end(GTK_BOX(row), bt_button(_("Connect"), NB_BT_CONNECT, d->mac), FALSE, FALSE, 0);
        else
            gtk_box_pack_end(GTK_BOX(row), bt_button(_("Pair"), NB_BT_PAIR, d->mac), FALSE, FALSE, 0);
        if (d->paired)
            gtk_box_pack_end(GTK_BOX(row), bt_button(_("Remove"), NB_BT_REMOVE, d->mac), FALSE, FALSE, 0);

        gtk_box_pack_start(GTK_BOX(BT.list), row, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(BT.list), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    }
    gtk_widget_show_all(BT.list);
}

static void bt_refreshed(NbBtState *st, gpointer user) {
    (void)user;
    bt_set_busy(FALSE);
    gboolean keep = BT.keep;
    BT.keep = FALSE;
    gtk_widget_set_sensitive(BT.scan, FALSE);
    if (!st->installed) {
        clear_children(BT.list);
        gtk_widget_set_sensitive(BT.power, FALSE);
        gtk_label_set_text(GTK_LABEL(BT.status), _("Bluetooth tools (bluetoothctl) were not found. Install BlueZ."));
        return;
    }
    if (!st->available) {
        clear_children(BT.list);
        gtk_widget_set_sensitive(BT.power, FALSE);
        gtk_label_set_text(GTK_LABEL(BT.status), _("No Bluetooth adapter found."));
        return;
    }
    gtk_widget_set_sensitive(BT.power, TRUE);
    BT.loading = TRUE;
    gtk_switch_set_active(GTK_SWITCH(BT.power), st->powered);
    BT.loading = FALSE;

    if (!st->powered) {
        clear_children(BT.list);
        gtk_label_set_text(GTK_LABEL(BT.status), _("Bluetooth is off"));
        return;
    }
    gtk_widget_set_sensitive(BT.scan, TRUE);
    bt_fill_list(st);
    if (!keep) gtk_label_set_text(GTK_LABEL(BT.status), "");
}

static void bt_refresh(int scan_secs) {
    if (BT.busy) return;
    bt_set_busy(TRUE);
    if (!BT.keep) gtk_label_set_text(GTK_LABEL(BT.status), scan_secs ? _("Scanning…") : _("Loading…"));
    nb_bt_refresh_async(scan_secs, bt_refreshed, NULL);
}

static void on_bt_power(GObject *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    if (BT.loading || BT.busy) return;
    bt_run(gtk_switch_get_active(GTK_SWITCH(sw)) ? NB_BT_POWER_ON : NB_BT_POWER_OFF, NULL, _("Loading…"));
}

static void on_bt_scan(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    bt_refresh(8);
}

static GtkWidget *page_bluetooth(void) {
    BT.power = gtk_switch_new();
    g_signal_connect(BT.power, "notify::active", G_CALLBACK(on_bt_power), NULL);
    GtkWidget *grid = new_grid();
    add_row(grid, 0, _("Bluetooth"), BT.power);

    BT.scan = gtk_button_new_with_label(_("Scan for devices"));
    g_signal_connect(BT.scan, "clicked", G_CALLBACK(on_bt_scan), NULL);
    BT.spin = gtk_spinner_new();
    gtk_widget_set_no_show_all(BT.spin, TRUE);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(tools), BT.scan, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tools), BT.spin, FALSE, FALSE, 0);

    BT.status = status_label();
    BT.list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), tools, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), BT.status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), BT.list, FALSE, FALSE, 0);
    return make_page(_("Bluetooth"), box);
}

/* ================================================================== */
/*  Sound (+ Bluetooth audio / A2DP)                                  */
/* ================================================================== */

static struct {
    GtkWidget *out_combo, *out_scale, *out_mute;
    GtkWidget *in_combo, *in_scale, *in_mute;
    GtkWidget *status, *bt_list;
    GtkWidget *sbc, *autosw, *wp_note, *wp_apply;
    gboolean loading, busy, keep;
    guint vol_timer[2];
    int vol_pending[2];
} SN;

enum { SN_OUT = 0, SN_IN = 1 };

static void sound_refresh(void);

static void sound_after_set(NbRes *res, guint n, gpointer user) {
    (void)n; (void)user;
    if (res[0].rc != 0) {
        gtk_label_set_text(GTK_LABEL(SN.status), _("Operation failed."));
        SN.keep = TRUE;
    }
    sound_refresh();
}

static void fill_device_combo(GtkWidget *combo, GPtrArray *devs, const char *current) {
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    for (guint i = 0; i < devs->len; i++) {
        const NbDev *d = g_ptr_array_index(devs, i);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), d->name, d->desc);
    }
    if (!current || !gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), current))
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), devs->len ? 0 : -1);
    gtk_widget_set_sensitive(combo, devs->len > 0);
}

static void on_profile_changed(GtkComboBox *combo, gpointer d) {
    (void)d;
    if (SN.loading) return;
    const char *card = g_object_get_data(G_OBJECT(combo), "card");
    const char *profile = gtk_combo_box_get_active_id(combo);
    if (!card || !profile) return;
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("pactl", "set-card-profile", card, profile, NULL));
    nb_batch_run(b, sound_after_set, NULL);
}

static void fill_bt_cards(GPtrArray *cards) {
    clear_children(SN.bt_list);
    gboolean any = FALSE;
    for (guint i = 0; i < cards->len; i++) {
        const NbCard *c = g_ptr_array_index(cards, i);
        if (!c->bluetooth) continue;
        any = TRUE;
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        GtkWidget *name = bold_label(c->desc, FALSE);
        gtk_widget_set_hexpand(name, TRUE);
        gtk_box_pack_start(GTK_BOX(row), name, TRUE, TRUE, 0);

        GtkWidget *combo = gtk_combo_box_text_new();
        for (guint k = 0; k < c->profiles->len; k++) {
            const NbProfile *p = g_ptr_array_index(c->profiles, k);
            if (!p->available && g_strcmp0(p->id, c->active) != 0) continue;
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), p->id, p->desc);
        }
        if (c->active) gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), c->active);
        g_object_set_data_full(G_OBJECT(combo), "card", g_strdup(c->name), g_free);
        g_signal_connect(combo, "changed", G_CALLBACK(on_profile_changed), NULL);
        gtk_box_pack_end(GTK_BOX(row), combo, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(SN.bt_list), row, FALSE, FALSE, 4);
    }
    if (!any)
        gtk_box_pack_start(GTK_BOX(SN.bt_list), info_label(_("No Bluetooth audio devices are connected.")), FALSE, FALSE, 0);
    gtk_widget_show_all(SN.bt_list);
}

static void sound_refreshed(NbRes *res, guint n, gpointer user) {
    (void)n; (void)user;
    SN.busy = FALSE;
    if (res[0].rc == -1) {                        /* no pactl */
        gtk_label_set_text(GTK_LABEL(SN.status), _("Audio unavailable (is pactl installed?)"));
        gtk_widget_set_sensitive(SN.out_combo, FALSE);
        gtk_widget_set_sensitive(SN.in_combo, FALSE);
        return;
    }
    if (!SN.keep) gtk_label_set_text(GTK_LABEL(SN.status), "");
    SN.keep = FALSE;
    SN.loading = TRUE;

    char *def_sink = nb_default_device(res[0].out, FALSE);
    char *def_src = nb_default_device(res[0].out, TRUE);
    GPtrArray *sinks = nb_parse_pa_devices(res[1].out, FALSE);
    GPtrArray *srcs = nb_parse_pa_devices(res[2].out, TRUE);
    fill_device_combo(SN.out_combo, sinks, def_sink);
    fill_device_combo(SN.in_combo, srcs, def_src);

    int v = nb_parse_percent(res[3].out);
    gtk_range_set_value(GTK_RANGE(SN.out_scale), v < 0 ? 0 : MIN(v, 100));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(SN.out_mute), nb_parse_yes(res[4].out));
    gtk_widget_set_sensitive(SN.out_scale, sinks->len > 0);
    gtk_widget_set_sensitive(SN.out_mute, sinks->len > 0);
    v = nb_parse_percent(res[5].out);
    gtk_range_set_value(GTK_RANGE(SN.in_scale), v < 0 ? 0 : MIN(v, 100));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(SN.in_mute), nb_parse_yes(res[6].out));
    gtk_widget_set_sensitive(SN.in_scale, srcs->len > 0);
    gtk_widget_set_sensitive(SN.in_mute, srcs->len > 0);

    GPtrArray *cards = nb_parse_pa_cards(res[7].out);
    fill_bt_cards(cards);
    g_ptr_array_free(cards, TRUE);

    /* WirePlumber options (A2DP) */
    int maj = 0, min = 0;
    gboolean have_wp = res[8].rc == 0 && nb_wp_version(res[8].out, &maj, &min);
    gboolean supported = have_wp && nb_wp_supported(maj, min);
    gboolean sbc, noauto;
    nb_wp_conf_read(&sbc, &noauto);
    gtk_switch_set_active(GTK_SWITCH(SN.sbc), sbc);
    gtk_switch_set_active(GTK_SWITCH(SN.autosw), noauto);
    gtk_widget_set_sensitive(SN.sbc, supported);
    gtk_widget_set_sensitive(SN.autosw, supported);
    gtk_widget_set_sensitive(SN.wp_apply, supported);
    gtk_label_set_text(GTK_LABEL(SN.wp_note),
        supported ? _("Applying restarts the audio session manager (WirePlumber); sound pauses for a moment.")
        : have_wp ? _("These options need WirePlumber 0.5 or newer.")
                  : _("WirePlumber was not found: these options are not available."));

    SN.loading = FALSE;
    g_free(def_sink); g_free(def_src);
    g_ptr_array_free(sinks, TRUE);
    g_ptr_array_free(srcs, TRUE);
}

static void sound_refresh(void) {
    if (SN.busy) return;
    SN.busy = TRUE;
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("pactl", "info", NULL));                                        /* 0 */
    nb_batch_add(b, nb_argv("pactl", "list", "sinks", NULL));                               /* 1 */
    nb_batch_add(b, nb_argv("pactl", "list", "sources", NULL));                             /* 2 */
    nb_batch_add(b, nb_argv("pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL));           /* 3 */
    nb_batch_add(b, nb_argv("pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL));             /* 4 */
    nb_batch_add(b, nb_argv("pactl", "get-source-volume", "@DEFAULT_SOURCE@", NULL));       /* 5 */
    nb_batch_add(b, nb_argv("pactl", "get-source-mute", "@DEFAULT_SOURCE@", NULL));         /* 6 */
    nb_batch_add(b, nb_argv("pactl", "list", "cards", NULL));                               /* 7 */
    nb_batch_add(b, nb_argv("wireplumber", "--version", NULL));                             /* 8 */
    nb_batch_run(b, sound_refreshed, NULL);
}

static void on_device_changed(GtkComboBox *combo, gpointer which) {
    if (SN.loading) return;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("pactl", GPOINTER_TO_INT(which) == SN_IN ? "set-default-source" : "set-default-sink",
                            id, NULL));
    nb_batch_run(b, sound_after_set, NULL);
}

static gboolean volume_timer_cb(gpointer which) {
    int w = GPOINTER_TO_INT(which);
    SN.vol_timer[w] = 0;
    char pct[16];
    g_snprintf(pct, sizeof pct, "%d%%", NB_CLAMP(SN.vol_pending[w], 0, 100));
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("pactl", w == SN_IN ? "set-source-volume" : "set-sink-volume",
                            w == SN_IN ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", pct, NULL));
    nb_batch_run(b, NULL, NULL);
    return G_SOURCE_REMOVE;
}

static void on_volume_changed(GtkRange *r, gpointer which) {
    if (SN.loading) return;
    int w = GPOINTER_TO_INT(which);
    SN.vol_pending[w] = (int)(gtk_range_get_value(r) + 0.5);
    if (!SN.vol_timer[w]) SN.vol_timer[w] = g_timeout_add(150, volume_timer_cb, which);   /* drag = one command */
}

static void on_mute_toggled(GtkToggleButton *t, gpointer which) {
    if (SN.loading) return;
    int w = GPOINTER_TO_INT(which);
    NbBatch *b = nb_batch_new();
    nb_batch_add(b, nb_argv("pactl", w == SN_IN ? "set-source-mute" : "set-sink-mute",
                            w == SN_IN ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@",
                            gtk_toggle_button_get_active(t) ? "1" : "0", NULL));
    nb_batch_run(b, NULL, NULL);
}

static void wp_restarted(NbRes *res, guint n, gpointer user) {
    (void)n; (void)user;
    gtk_widget_set_sensitive(SN.wp_apply, TRUE);
    gtk_label_set_text(GTK_LABEL(SN.status),
        res[0].rc == 0 ? _("Audio services restarted.") : _("Could not restart WirePlumber."));
    SN.keep = TRUE;
    sound_refresh();
}

static void on_wp_apply(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    gboolean sbc = gtk_switch_get_active(GTK_SWITCH(SN.sbc));
    gboolean noauto = gtk_switch_get_active(GTK_SWITCH(SN.autosw));
    if (!nb_wp_conf_write(sbc, noauto)) {
        gtk_label_set_text(GTK_LABEL(SN.status), _("Could not write the WirePlumber configuration."));
        return;
    }
    gtk_widget_set_sensitive(SN.wp_apply, FALSE);
    NbBatch *bt = nb_batch_new();
    nb_batch_add(bt, nb_argv("systemctl", "--user", "restart", "wireplumber", NULL));
    nb_batch_run(bt, wp_restarted, NULL);
}

static GtkWidget *volume_scale(int which) {
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_value_pos(GTK_SCALE(s), GTK_POS_RIGHT);
    gtk_widget_set_size_request(s, 260, -1);
    g_signal_connect(s, "value-changed", G_CALLBACK(on_volume_changed), GINT_TO_POINTER(which));
    return s;
}

static GtkWidget *page_sound(void) {
    GtkWidget *out = new_grid(), *in = new_grid(), *opt = new_grid();

    SN.out_combo = gtk_combo_box_text_new();
    g_signal_connect(SN.out_combo, "changed", G_CALLBACK(on_device_changed), GINT_TO_POINTER(SN_OUT));
    SN.out_scale = volume_scale(SN_OUT);
    SN.out_mute = gtk_check_button_new_with_label(_("Mute"));
    g_signal_connect(SN.out_mute, "toggled", G_CALLBACK(on_mute_toggled), GINT_TO_POINTER(SN_OUT));
    add_row(out, 0, _("Output device"), SN.out_combo);
    add_row(out, 1, _("Volume"), SN.out_scale);
    add_row(out, 2, "", SN.out_mute);

    SN.in_combo = gtk_combo_box_text_new();
    g_signal_connect(SN.in_combo, "changed", G_CALLBACK(on_device_changed), GINT_TO_POINTER(SN_IN));
    SN.in_scale = volume_scale(SN_IN);
    SN.in_mute = gtk_check_button_new_with_label(_("Mute"));
    g_signal_connect(SN.in_mute, "toggled", G_CALLBACK(on_mute_toggled), GINT_TO_POINTER(SN_IN));
    add_row(in, 0, _("Input device"), SN.in_combo);
    add_row(in, 1, _("Volume"), SN.in_scale);
    add_row(in, 2, "", SN.in_mute);

    SN.bt_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    SN.sbc = gtk_switch_new();
    SN.autosw = gtk_switch_new();
    add_row(opt, 0, _("Use high-quality SBC (SBC-XQ)"), SN.sbc);
    add_row(opt, 1, _("Don't switch to the headset profile automatically"), SN.autosw);
    SN.wp_apply = gtk_button_new_with_label(_("Apply and restart audio"));
    gtk_widget_set_halign(SN.wp_apply, GTK_ALIGN_START);
    g_signal_connect(SN.wp_apply, "clicked", G_CALLBACK(on_wp_apply), NULL);
    SN.wp_note = note_label("");

    SN.status = status_label();

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Output")), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), out, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Input")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), in, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Bluetooth audio (A2DP)")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box),
        note_label(_("A2DP gives high-quality stereo playback. The headset profile (HSP/HFP) enables the "
                     "microphone but sounds worse. Choose the profile, and with it the codec, for each device.")),
        FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), SN.bt_list, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), section_label(_("Bluetooth audio options")), FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), opt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), SN.wp_apply, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), SN.wp_note, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), SN.status, FALSE, FALSE, 0);
    return make_page(_("Sound and audio"), box);
}

/* ================================================================== */
/*  page switching: refresh on show, hide Apply on immediate pages    */
/* ================================================================== */

static void on_stack_page(GObject *o, GParamSpec *p, gpointer d) {
    (void)o; (void)p; (void)d;
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(A.stack));
    if (!page) return;
    gboolean form = !strcmp(page, "appearance") || !strcmp(page, "keyboard") ||
                    !strcmp(page, "osd") || !strcmp(page, "language");
    if (A.action_bar) gtk_widget_set_visible(A.action_bar, form);

    if      (!strcmp(page, "wifi"))      wifi_refresh(FALSE);
    else if (!strcmp(page, "bluetooth")) bt_refresh(0);
    else if (!strcmp(page, "sound"))     sound_refresh();
}

#endif /* NEDE_NETPAGES_H */
