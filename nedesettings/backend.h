/*
 * backend.h — Wi-Fi / Bluetooth / Sound back end for NeDE Settings.
 * GLib + GIO only (no GTK), so everything here can be tested with fake
 * nmcli / bluetoothctl / pactl scripts.
 *
 * Tools used (nothing is linked, everything is spawned without a shell):
 *   nmcli          NetworkManager   (Wi-Fi)
 *   bluetoothctl   BlueZ            (Bluetooth)
 *   pactl          PipeWire/Pulse   (sound devices, volume, card profiles)
 *   wireplumber    only `--version`, to know whether its 0.5 config applies
 *
 * Every command runs with LC_ALL=C so the output can be parsed, in a worker
 * thread (GTask); callbacks come back on the main loop.
 */

#ifndef NEDE_BACKEND_H
#define NEDE_BACKEND_H

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#define NB_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

/* ====================================================================== */
/*  running commands                                                      */
/* ====================================================================== */

typedef struct {
    int   rc;        /* exit status; -1 = could not start (not installed), -2 = killed */
    char *out;       /* stdout (never NULL) */
    char *err;       /* stderr (never NULL) */
} NbRes;

static inline char **nb_argv(const char *first, ...) G_GNUC_NULL_TERMINATED;
static inline char **nb_argv(const char *first, ...) {
    GPtrArray *a = g_ptr_array_new();
    va_list ap;
    va_start(ap, first);
    for (const char *s = first; s; s = va_arg(ap, const char *)) g_ptr_array_add(a, g_strdup(s));
    va_end(ap);
    g_ptr_array_add(a, NULL);
    return (char **)g_ptr_array_free(a, FALSE);
}

static inline void nb_res_clear(NbRes *r) {
    g_free(r->out);
    g_free(r->err);
    r->out = r->err = NULL;
}

static inline void nb_run(char **argv, NbRes *r) {
    char **env = g_get_environ();
    env = g_environ_unsetenv(env, "LANGUAGE");
    env = g_environ_setenv(env, "LC_ALL", "C", TRUE);

    int status = 0;
    GError *e = NULL;
    r->out = r->err = NULL;
    if (!g_spawn_sync(NULL, argv, env, G_SPAWN_SEARCH_PATH, NULL, NULL,
                      &r->out, &r->err, &status, &e)) {
        g_clear_error(&e);
        r->rc = -1;
    } else {
        r->rc = WIFEXITED(status) ? WEXITSTATUS(status) : -2;
    }
    g_strfreev(env);
    if (!r->out) r->out = g_strdup("");
    if (!r->err) r->err = g_strdup("");
}

/* a list of commands run one after another in one worker thread */
typedef struct { GPtrArray *argvs; } NbBatch;
typedef void (*NbBatchCb)(NbRes *res, guint n, gpointer user);

typedef struct {
    NbBatch  *b;
    NbRes    *res;
    guint     n;
    NbBatchCb cb;
    gpointer  user;
} NbJob;

static inline NbBatch *nb_batch_new(void) {
    NbBatch *b = g_new0(NbBatch, 1);
    b->argvs = g_ptr_array_new_with_free_func((GDestroyNotify)g_strfreev);
    return b;
}

static inline void nb_batch_add(NbBatch *b, char **argv) { g_ptr_array_add(b->argvs, argv); }

static inline void nb_batch_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)c;
    NbJob *j = data;
    j->n = j->b->argvs->len;
    j->res = g_new0(NbRes, j->n);
    for (guint i = 0; i < j->n; i++) nb_run(g_ptr_array_index(j->b->argvs, i), &j->res[i]);
    g_task_return_boolean(task, TRUE);
}

static inline void nb_batch_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src; (void)res;
    NbJob *j = user;
    if (j->cb) j->cb(j->res, j->n, j->user);
    for (guint i = 0; i < j->n; i++) nb_res_clear(&j->res[i]);
    g_free(j->res);
    g_ptr_array_free(j->b->argvs, TRUE);
    g_free(j->b);
    g_free(j);
}

/* Consumes b. cb may be NULL (fire and forget). */
static inline void nb_batch_run(NbBatch *b, NbBatchCb cb, gpointer user) {
    NbJob *j = g_new0(NbJob, 1);
    j->b = b; j->cb = cb; j->user = user;
    GTask *t = g_task_new(NULL, NULL, nb_batch_done, j);
    g_task_set_task_data(t, j, NULL);
    g_task_run_in_thread(t, nb_batch_thread);
    g_object_unref(t);
}

static inline gboolean nb_has_program(const char *name) {
    char *f = g_find_program_in_path(name);
    gboolean ok = (f != NULL);
    g_free(f);
    return ok;
}

/* ====================================================================== */
/*  small text helpers                                                    */
/* ====================================================================== */

/* first "NN%" in the text, or -1: "Volume: front-left: 65536 / 100% / 0 dB" */
static inline int nb_parse_percent(const char *s) {
    if (!s) return -1;
    const char *p = strchr(s, '%');
    if (!p) return -1;
    const char *q = p;
    while (q > s && g_ascii_isdigit(q[-1])) q--;
    if (q == p) return -1;
    return atoi(q);
}

static inline gboolean nb_parse_yes(const char *s) { return s && strstr(s, "yes") != NULL; }

/* the text after "key: " on the first line that starts with it (after blanks) */
static inline char *nb_line_value(const char *text, const char *key) {
    gsize kl = strlen(key);
    char **lines = g_strsplit(text ? text : "", "\n", -1);
    char *val = NULL;
    for (int i = 0; lines[i] && !val; i++) {
        const char *l = lines[i];
        while (*l == ' ' || *l == '\t') l++;
        if (strncmp(l, key, kl) == 0 && l[kl] == ':') {
            const char *v = l + kl + 1;
            while (*v == ' ' || *v == '\t') v++;
            val = g_strstrip(g_strdup(v));
        }
    }
    g_strfreev(lines);
    return val;
}

/* removes ANSI escape sequences, \r and readline markers */
static inline char *nb_strip_ansi(const char *s) {
    GString *o = g_string_new(NULL);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == 0x1b) {
            p++;
            if (*p == '[') {
                p++;
                while (*p && !(*p >= 0x40 && *p <= 0x7e)) p++;
                if (!*p) break;
            } else if (!*p) break;
            continue;
        }
        if (*p == '\r' || *p == 0x01 || *p == 0x02) continue;
        g_string_append_c(o, (char)*p);
    }
    return g_string_free(o, FALSE);
}

/* ====================================================================== */
/*  Wi-Fi (nmcli)                                                         */
/* ====================================================================== */

/* terse nmcli: fields separated by ':'; ':' and '\' inside a field are escaped with '\' */
static inline char **nb_split_terse(const char *line) {
    GPtrArray *f = g_ptr_array_new();
    GString *cur = g_string_new(NULL);
    for (const char *p = line; *p; p++) {
        if (*p == '\\' && (p[1] == ':' || p[1] == '\\')) { g_string_append_c(cur, p[1]); p++; }
        else if (*p == ':') { g_ptr_array_add(f, g_string_free(cur, FALSE)); cur = g_string_new(NULL); }
        else g_string_append_c(cur, *p);
    }
    g_ptr_array_add(f, g_string_free(cur, FALSE));
    g_ptr_array_add(f, NULL);
    return (char **)g_ptr_array_free(f, FALSE);
}

typedef struct {
    char    *ssid;
    int      signal;
    char    *security;      /* "" for an open network */
    gboolean active, secure, saved;
} NbWifi;

static inline void nb_wifi_free(gpointer p) {
    NbWifi *w = p;
    if (!w) return;
    g_free(w->ssid);
    g_free(w->security);
    g_free(w);
}

static inline gint nb_wifi_cmp(gconstpointer a, gconstpointer b) {
    const NbWifi *x = *(NbWifi *const *)a, *y = *(NbWifi *const *)b;
    if (x->active != y->active) return x->active ? -1 : 1;
    if (x->signal != y->signal) return y->signal - x->signal;
    return g_utf8_collate(x->ssid, y->ssid);
}

/* nmcli -t -f NAME,TYPE connection show -> set of saved Wi-Fi profile names */
static inline GHashTable *nb_parse_saved_wifi(const char *out) {
    GHashTable *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if (!*lines[i]) continue;
        char **f = nb_split_terse(lines[i]);
        if (g_strv_length(f) >= 2 && *f[0] &&
            (g_strcmp0(f[1], "802-11-wireless") == 0 || g_strcmp0(f[1], "wifi") == 0))
            g_hash_table_add(set, g_strdup(f[0]));
        g_strfreev(f);
    }
    g_strfreev(lines);
    return set;
}

/* nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY device wifi list. One entry per SSID
 * (strongest signal), hidden networks (empty SSID) skipped, active network first. */
static inline GPtrArray *nb_parse_wifi(const char *out, GHashTable *saved) {
    GHashTable *best = g_hash_table_new(g_str_hash, g_str_equal);   /* ssid -> NbWifi*, keys owned by NbWifi */
    GPtrArray *all = g_ptr_array_new_with_free_func(nb_wifi_free);
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if (!*lines[i]) continue;
        char **f = nb_split_terse(lines[i]);
        if (g_strv_length(f) == 4 && *f[1]) {                /* exactly IN-USE,SSID,SIGNAL,SECURITY */
            NbWifi *w = g_new0(NbWifi, 1);
            w->active = strchr(f[0], '*') != NULL;
            w->ssid = g_strdup(f[1]);
            w->signal = NB_CLAMP(atoi(f[2]), 0, 100);
            w->security = g_strdup((g_strcmp0(f[3], "--") == 0) ? "" : f[3]);
            w->secure = *w->security != '\0';
            w->saved = saved && g_hash_table_contains(saved, w->ssid);

            NbWifi *old = g_hash_table_lookup(best, w->ssid);
            if (!old) {
                g_hash_table_insert(best, w->ssid, w);
                g_ptr_array_add(all, w);
            } else {
                if (w->signal > old->signal) old->signal = w->signal;
                if (w->active) old->active = TRUE;
                nb_wifi_free(w);
            }
        }                                                  /* empty SSID = hidden network: not listed */
        g_strfreev(f);
    }
    g_strfreev(lines);
    g_hash_table_destroy(best);
    g_ptr_array_sort(all, nb_wifi_cmp);
    return all;
}

/* ssid / profile names go to argv: refuse anything nmcli could take as an option */
static inline gboolean nb_name_ok(const char *s) {
    return s && *s && s[0] != '-' && strlen(s) <= 64 && g_utf8_validate(s, -1, NULL);
}

/* ====================================================================== */
/*  Bluetooth (bluetoothctl)                                              */
/* ====================================================================== */

typedef struct {
    char    *mac;
    char    *name;
    char    *icon;          /* "audio-headset", "input-keyboard", ... or "" */
    gboolean paired, trusted, connected;
} NbBt;

static inline void nb_bt_free(gpointer p) {
    NbBt *d = p;
    if (!d) return;
    g_free(d->mac); g_free(d->name); g_free(d->icon);
    g_free(d);
}

static inline gboolean nb_valid_mac(const char *s) {
    if (!s || strlen(s) != 17) return FALSE;
    for (int i = 0; i < 17; i++) {
        if (i % 3 == 2) { if (s[i] != ':') return FALSE; }
        else if (!g_ascii_isxdigit(s[i])) return FALSE;
    }
    return TRUE;
}

/* "bluetoothctl devices": lines "Device AA:BB:CC:DD:EE:FF Some Name" */
static inline GPtrArray *nb_parse_bt_devices(const char *out) {
    GPtrArray *list = g_ptr_array_new_with_free_func(nb_bt_free);
    char *clean = nb_strip_ansi(out ? out : "");
    char **lines = g_strsplit(clean, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        const char *l = lines[i];
        if (!g_str_has_prefix(l, "Device ")) continue;
        l += 7;
        if (strlen(l) < 17) continue;
        char *mac = g_strndup(l, 17);
        if (!nb_valid_mac(mac)) { g_free(mac); continue; }
        const char *name = l + 17;
        while (*name == ' ') name++;
        NbBt *d = g_new0(NbBt, 1);
        d->mac = mac;
        d->name = g_strdup(*name ? name : mac);
        d->icon = g_strdup("");
        g_ptr_array_add(list, d);
    }
    g_strfreev(lines);
    g_free(clean);
    return list;
}

/* "bluetoothctl info MAC" */
static inline void nb_parse_bt_info(const char *out, NbBt *d) {
    char *clean = nb_strip_ansi(out ? out : "");
    char *alias = nb_line_value(clean, "Alias");
    char *name = nb_line_value(clean, "Name");
    char *icon = nb_line_value(clean, "Icon");
    char *v;
    if ((alias && *alias) || (name && *name)) {
        g_free(d->name);
        d->name = g_strdup(alias && *alias ? alias : name);
    }
    if (icon) { g_free(d->icon); d->icon = icon; icon = NULL; }
    v = nb_line_value(clean, "Paired");    d->paired    = nb_parse_yes(v); g_free(v);
    v = nb_line_value(clean, "Trusted");   d->trusted   = nb_parse_yes(v); g_free(v);
    v = nb_line_value(clean, "Connected"); d->connected = nb_parse_yes(v); g_free(v);
    g_free(alias); g_free(name); g_free(icon); g_free(clean);
}

/* Unnamed devices show up as their MAC with dashes: noise in a scan list */
static inline gboolean nb_bt_nameless(const NbBt *d) {
    char *dashed = g_strdelimit(g_strdup(d->mac), ":", '-');
    gboolean r = g_ascii_strcasecmp(d->name, dashed) == 0 || g_ascii_strcasecmp(d->name, d->mac) == 0;
    g_free(dashed);
    return r;
}

static inline gint nb_bt_cmp(gconstpointer a, gconstpointer b) {
    const NbBt *x = *(NbBt *const *)a, *y = *(NbBt *const *)b;
    if (x->connected != y->connected) return x->connected ? -1 : 1;
    if (x->paired != y->paired) return x->paired ? -1 : 1;
    return g_utf8_collate(x->name, y->name);
}

typedef struct {
    gboolean installed;     /* bluetoothctl exists                */
    gboolean available;     /* there is a Bluetooth adapter       */
    gboolean powered;
    GPtrArray *devs;        /* NbBt*, scan noise already removed  */
} NbBtState;

static inline void nb_bt_state_free(NbBtState *s) {
    if (!s) return;
    if (s->devs) g_ptr_array_free(s->devs, TRUE);
    g_free(s);
}

typedef void (*NbBtCb)(NbBtState *st, gpointer user);
typedef struct { int scan_secs; NbBtCb cb; gpointer user; } NbBtJob;

static inline NbBtState *nb_bt_collect(int scan_secs) {
    NbBtState *st = g_new0(NbBtState, 1);
    st->devs = g_ptr_array_new_with_free_func(nb_bt_free);
    NbRes r;

    char **sh = nb_argv("bluetoothctl", "show", NULL);
    nb_run(sh, &r);
    g_strfreev(sh);
    if (r.rc == -1) { nb_res_clear(&r); return st; }
    st->installed = TRUE;
    char *clean = nb_strip_ansi(r.out);
    st->available = r.rc == 0 && strstr(clean, "No default controller") == NULL && strstr(clean, "Controller ") != NULL;
    char *p = nb_line_value(clean, "Powered");
    st->powered = nb_parse_yes(p);
    g_free(p); g_free(clean); nb_res_clear(&r);
    if (!st->available) return st;

    if (scan_secs > 0 && st->powered) {
        char t[16];
        g_snprintf(t, sizeof t, "%d", scan_secs);
        char **sc = nb_argv("bluetoothctl", "--timeout", t, "scan", "on", NULL);
        nb_run(sc, &r);
        g_strfreev(sc);
        nb_res_clear(&r);
    }

    char **dv = nb_argv("bluetoothctl", "devices", NULL);
    nb_run(dv, &r);
    g_strfreev(dv);
    GPtrArray *all = nb_parse_bt_devices(r.out);
    nb_res_clear(&r);
    for (guint i = 0; i < all->len; i++) {
        NbBt *d = g_ptr_array_index(all, i);
        char **inf = nb_argv("bluetoothctl", "info", d->mac, NULL);
        nb_run(inf, &r);
        g_strfreev(inf);
        nb_parse_bt_info(r.out, d);
        nb_res_clear(&r);
        if (!d->paired && !d->connected && nb_bt_nameless(d)) continue;
        g_ptr_array_add(st->devs, d);
        g_ptr_array_index(all, i) = NULL;                 /* now owned by st->devs */
    }
    g_ptr_array_free(all, TRUE);                          /* frees the skipped ones; moved ones are NULL */
    g_ptr_array_sort(st->devs, nb_bt_cmp);
    return st;
}

static inline void nb_bt_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)c;
    NbBtJob *j = data;
    g_task_return_pointer(task, nb_bt_collect(j->scan_secs), NULL);
}

static inline void nb_bt_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src;
    NbBtJob *j = user;
    NbBtState *st = g_task_propagate_pointer(G_TASK(res), NULL);
    if (j->cb) j->cb(st, j->user);
    nb_bt_state_free(st);
    g_free(j);
}

/* scan_secs > 0: scan for that long first. cb gets the state (freed afterwards). */
static inline void nb_bt_refresh_async(int scan_secs, NbBtCb cb, gpointer user) {
    NbBtJob *j = g_new0(NbBtJob, 1);
    j->scan_secs = scan_secs; j->cb = cb; j->user = user;
    GTask *t = g_task_new(NULL, NULL, nb_bt_done, j);
    g_task_set_task_data(t, j, NULL);
    g_task_run_in_thread(t, nb_bt_thread);
    g_object_unref(t);
}

/* ---- actions ---- */

typedef enum { NB_BT_POWER_ON, NB_BT_POWER_OFF, NB_BT_CONNECT, NB_BT_DISCONNECT,
               NB_BT_PAIR, NB_BT_REMOVE } NbBtAction;

typedef struct {
    gboolean ok;
    gboolean partial;       /* pair: paired and trusted, but connecting failed */
} NbAct;

typedef void (*NbActCb)(NbAct *a, gpointer user);
typedef struct { NbBtAction action; char *mac; NbActCb cb; gpointer user; } NbActJob;

/* bluetoothctl reports many failures in text with exit status 0 */
static inline gboolean nb_bt_ok(const NbRes *r, const char *tolerated) {
    if (r->rc != 0) return FALSE;
    const char *bad = "Failed";
    char *o = nb_strip_ansi(r->out), *e = nb_strip_ansi(r->err);
    gboolean failed = strstr(o, bad) || strstr(e, bad) || strstr(o, "not available") ||
                      strstr(o, "No default controller");
    if (failed && tolerated && (strstr(o, tolerated) || strstr(e, tolerated))) failed = FALSE;
    g_free(o); g_free(e);
    return !failed;
}

/* one bluetoothctl call; the first try registers a no-input agent so that
 * "just works" pairing (headphones, speakers) can finish without a prompt */
static inline gboolean nb_bt_cmd(const char *timeout, const char *tolerated, const char *a1,
                          const char *a2, gboolean agent) {
    NbRes r;
    gboolean ok;
    GPtrArray *v = g_ptr_array_new();
    g_ptr_array_add(v, (gpointer)"bluetoothctl");
    if (agent) { g_ptr_array_add(v, (gpointer)"--agent"); g_ptr_array_add(v, (gpointer)"NoInputNoOutput"); }
    if (timeout) { g_ptr_array_add(v, (gpointer)"--timeout"); g_ptr_array_add(v, (gpointer)timeout); }
    g_ptr_array_add(v, (gpointer)a1);
    if (a2) g_ptr_array_add(v, (gpointer)a2);
    g_ptr_array_add(v, NULL);
    nb_run((char **)v->pdata, &r);
    g_ptr_array_free(v, TRUE);

    if (agent && r.rc != 0 && (strstr(r.err, "nrecognized") || strstr(r.err, "nknown option") ||
                               strstr(r.out, "Usage:") || strstr(r.err, "Usage:"))) {
        nb_res_clear(&r);
        return nb_bt_cmd(timeout, tolerated, a1, a2, FALSE);      /* old bluetoothctl: no --agent */
    }
    ok = nb_bt_ok(&r, tolerated);
    nb_res_clear(&r);
    return ok;
}

static inline void nb_bt_act_thread(GTask *task, gpointer src, gpointer data, GCancellable *c) {
    (void)src; (void)c;
    NbActJob *j = data;
    NbAct *a = g_new0(NbAct, 1);
    if (j->action >= NB_BT_CONNECT && !nb_valid_mac(j->mac)) {
        g_task_return_pointer(task, a, NULL);
        return;
    }
    switch (j->action) {
    case NB_BT_POWER_ON:   a->ok = nb_bt_cmd(NULL, "already", "power", "on", FALSE);  break;
    case NB_BT_POWER_OFF:  a->ok = nb_bt_cmd(NULL, "already", "power", "off", FALSE); break;
    case NB_BT_CONNECT:    a->ok = nb_bt_cmd("30", "AlreadyConnected", "connect", j->mac, FALSE); break;
    case NB_BT_DISCONNECT: a->ok = nb_bt_cmd("15", "NotConnected", "disconnect", j->mac, FALSE); break;
    case NB_BT_REMOVE:     a->ok = nb_bt_cmd("15", "DoesNotExist", "remove", j->mac, FALSE); break;
    case NB_BT_PAIR:
        a->ok = nb_bt_cmd("45", "AlreadyExists", "pair", j->mac, TRUE);
        if (a->ok) {
            nb_bt_cmd("15", NULL, "trust", j->mac, FALSE);
            if (!nb_bt_cmd("30", "AlreadyConnected", "connect", j->mac, FALSE)) a->partial = TRUE;
        }
        break;
    }
    g_task_return_pointer(task, a, NULL);
}

static inline void nb_bt_act_done(GObject *src, GAsyncResult *res, gpointer user) {
    (void)src;
    NbActJob *j = user;
    NbAct *a = g_task_propagate_pointer(G_TASK(res), NULL);
    if (j->cb) j->cb(a, j->user);
    g_free(a);
    g_free(j->mac);
    g_free(j);
}

static inline void nb_bt_action_async(NbBtAction action, const char *mac, NbActCb cb, gpointer user) {
    NbActJob *j = g_new0(NbActJob, 1);
    j->action = action; j->mac = g_strdup(mac ? mac : ""); j->cb = cb; j->user = user;
    GTask *t = g_task_new(NULL, NULL, nb_bt_act_done, j);
    g_task_set_task_data(t, j, NULL);
    g_task_run_in_thread(t, nb_bt_act_thread);
    g_object_unref(t);
}

/* ====================================================================== */
/*  Sound (pactl)                                                         */
/* ====================================================================== */

typedef struct { char *name, *desc; } NbDev;

static inline void nb_dev_free(gpointer p) {
    NbDev *d = p;
    if (!d) return;
    g_free(d->name); g_free(d->desc); g_free(d);
}

/* `pactl list sinks|sources`. Monitors of sinks are not real inputs: skipped. */
static inline GPtrArray *nb_parse_pa_devices(const char *out, gboolean sources) {
    GPtrArray *list = g_ptr_array_new_with_free_func(nb_dev_free);
    const char *head = sources ? "Source #" : "Sink #";
    NbDev *cur = NULL;
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        const char *l = lines[i];
        if (g_str_has_prefix(l, head)) {
            cur = g_new0(NbDev, 1);
            g_ptr_array_add(list, cur);
            continue;
        }
        if (!cur) continue;
        while (*l == ' ' || *l == '\t') l++;
        if (!cur->name && g_str_has_prefix(l, "Name: ")) cur->name = g_strstrip(g_strdup(l + 6));
        else if (!cur->desc && g_str_has_prefix(l, "Description: ")) cur->desc = g_strstrip(g_strdup(l + 13));
    }
    g_strfreev(lines);
    for (guint i = 0; i < list->len; ) {                  /* drop incomplete entries and monitors */
        NbDev *d = g_ptr_array_index(list, i);
        if (!d->name || (sources && g_str_has_suffix(d->name, ".monitor"))) g_ptr_array_remove_index(list, i);
        else { if (!d->desc) d->desc = g_strdup(d->name); i++; }
    }
    return list;
}

typedef struct { char *id, *desc; gboolean available; } NbProfile;

static inline void nb_profile_free(gpointer p) {
    NbProfile *x = p;
    if (!x) return;
    g_free(x->id); g_free(x->desc); g_free(x);
}

typedef struct {
    char *name, *desc, *active;
    gboolean bluetooth;
    GPtrArray *profiles;        /* NbProfile* */
} NbCard;

static inline void nb_card_free(gpointer p) {
    NbCard *c = p;
    if (!c) return;
    g_free(c->name); g_free(c->desc); g_free(c->active);
    if (c->profiles) g_ptr_array_free(c->profiles, TRUE);
    g_free(c);
}

static inline char *nb_unquote(const char *v) {
    char *s = g_strstrip(g_strdup(v));
    gsize n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        char *r = g_strndup(s + 1, n - 2);
        g_free(s);
        return r;
    }
    return s;
}

/* `pactl list cards` */
static inline GPtrArray *nb_parse_pa_cards(const char *out) {
    enum { S_NONE, S_PROPS, S_PROFILES, S_OTHER } sec = S_NONE;
    GPtrArray *cards = g_ptr_array_new_with_free_func(nb_card_free);
    NbCard *cur = NULL;
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        const char *t = lines[i];
        if (g_str_has_prefix(t, "Card #")) {
            cur = g_new0(NbCard, 1);
            cur->profiles = g_ptr_array_new_with_free_func(nb_profile_free);
            g_ptr_array_add(cards, cur);
            sec = S_NONE;
            continue;
        }
        if (!cur) continue;
        while (*t == ' ' || *t == '\t') t++;
        if (!*t) continue;

        if (g_str_has_prefix(t, "Properties:"))       { sec = S_PROPS; continue; }
        if (g_str_has_prefix(t, "Profiles:"))         { sec = S_PROFILES; continue; }
        if (g_str_has_prefix(t, "Ports:"))            { sec = S_OTHER; continue; }
        if (g_str_has_prefix(t, "Active Profile:")) {
            g_free(cur->active);
            cur->active = g_strstrip(g_strdup(t + 15));
            sec = S_OTHER;
            continue;
        }
        if (sec == S_NONE && !cur->name && g_str_has_prefix(t, "Name: ")) {
            cur->name = g_strstrip(g_strdup(t + 6));
        } else if (sec == S_PROPS) {
            const char *eq = strstr(t, " = ");
            if (!eq) continue;
            char *key = g_strndup(t, (gsize)(eq - t));
            char *val = nb_unquote(eq + 3);
            if (g_strcmp0(key, "device.description") == 0) { g_free(cur->desc); cur->desc = g_strdup(val); }
            else if ((g_strcmp0(key, "device.api") == 0 && g_strcmp0(val, "bluez5") == 0) ||
                     (g_strcmp0(key, "device.bus") == 0 && g_strcmp0(val, "bluetooth") == 0))
                cur->bluetooth = TRUE;
            g_free(key); g_free(val);
        } else if (sec == S_PROFILES) {
            const char *sep = strstr(t, ": ");              /* ids may contain ':' but not ': ' */
            if (!sep) continue;
            NbProfile *p = g_new0(NbProfile, 1);
            p->id = g_strndup(t, (gsize)(sep - t));
            const char *rest = sep + 2;
            const char *paren = strstr(rest, " (sinks:");
            p->desc = paren ? g_strndup(rest, (gsize)(paren - rest)) : g_strdup(rest);
            p->available = strstr(rest, "available: no") == NULL;
            g_ptr_array_add(cur->profiles, p);
        }
    }
    g_strfreev(lines);
    for (guint i = 0; i < cards->len; ) {
        NbCard *c = g_ptr_array_index(cards, i);
        if (!c->name) { g_ptr_array_remove_index(cards, i); continue; }
        if (!c->desc) c->desc = g_strdup(c->name);
        if (g_str_has_prefix(c->name, "bluez_card.")) c->bluetooth = TRUE;
        i++;
    }
    return cards;
}

/* `pactl info`: "Default Sink: name" */
static inline char *nb_default_device(const char *info, gboolean source) {
    return nb_line_value(info, source ? "Default Source" : "Default Sink");
}

/* ====================================================================== */
/*  WirePlumber options for Bluetooth audio (WirePlumber 0.5 syntax)      */
/* ====================================================================== */

/* "Linked with libwireplumber 0.5.6" -> 0, 5 */
static inline gboolean nb_wp_version(const char *out, int *major, int *minor) {
    if (!out) return FALSE;
    const char *p = strstr(out, "Linked with libwireplumber ");
    if (p) p += strlen("Linked with libwireplumber ");
    else if ((p = strstr(out, "libwireplumber ")) != NULL) p += strlen("libwireplumber ");
    else p = out;
    for (const char *q = p; *q; q++) {
        int a, b;
        if (g_ascii_isdigit(*q) && (q == p || !g_ascii_isdigit(q[-1])) && sscanf(q, "%d.%d", &a, &b) == 2) {
            *major = a; *minor = b;
            return TRUE;
        }
    }
    return FALSE;
}

static inline gboolean nb_wp_supported(int major, int minor) { return major > 0 || minor >= 5; }

static inline char *nb_wp_conf_path(void) {
    return g_build_filename(g_get_user_config_dir(), "wireplumber", "wireplumber.conf.d",
                            "51-nede-bluetooth.conf", NULL);
}

static inline void nb_wp_conf_read(gboolean *sbc_xq, gboolean *no_autoswitch) {
    *sbc_xq = *no_autoswitch = FALSE;
    char *path = nb_wp_conf_path(), *c = NULL;
    if (g_file_get_contents(path, &c, NULL, NULL)) {
        *sbc_xq = strstr(c, "bluez5.enable-sbc-xq = true") != NULL;
        *no_autoswitch = strstr(c, "bluetooth.autoswitch-to-headset-profile = false") != NULL;
        g_free(c);
    }
    g_free(path);
}

/* Both options off = WirePlumber defaults: the file is removed. */
static inline gboolean nb_wp_conf_write(gboolean sbc_xq, gboolean no_autoswitch) {
    char *path = nb_wp_conf_path();
    gboolean ok;
    if (!sbc_xq && !no_autoswitch) {
        ok = (g_unlink(path) == 0) || !g_file_test(path, G_FILE_TEST_EXISTS);
    } else {
        GString *s = g_string_new("# Written by NeDE Settings (Sound -> Bluetooth audio)\n");
        if (sbc_xq)
            g_string_append(s, "monitor.bluez.properties = {\n    bluez5.enable-sbc-xq = true\n}\n");
        if (no_autoswitch)
            g_string_append(s, "wireplumber.settings = {\n    bluetooth.autoswitch-to-headset-profile = false\n}\n");
        char *dir = g_path_get_dirname(path);
        ok = g_mkdir_with_parents(dir, 0755) == 0 && g_file_set_contents(path, s->str, (gssize)s->len, NULL);
        g_free(dir);
        g_string_free(s, TRUE);
    }
    g_free(path);
    return ok;
}

#endif /* NEDE_BACKEND_H */
