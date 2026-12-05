/*
 * NeDE UAC (nedeuac) — polkit authentication agent, GTK3
 *
 * Build (unchanged):
 *   gcc -O2 -Wall -Wextra nedeuac.c -o nedeuac \
 *       $(pkg-config --cflags --libs gtk+-3.0 polkit-gobject-1 polkit-agent-1)
 *
 * How polkit expects an agent to behave (the old code broke every point):
 *   1. initiate_authentication() must finish ONLY when authentication is over
 *      (success, or the user gave up). polkitd treats the reply as the result,
 *      so answering at once = "not authorized" before a password is typed.
 *   2. A PolkitAgentSession is single-use: after a wrong password a new one is
 *      needed for the next attempt.
 *   3. The identity to authenticate as must be chosen from the list polkitd
 *      sends (preferably the current user), not simply the first entry
 *      (often root).
 *   4. The cancellable must be honoured (the requesting program may go away).
 *
 * Memory notes are marked with [RAM].
 */

#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE

#include <gtk/gtk.h>
#include <glib-unix.h>
#include <polkit/polkit.h>
#include <polkitagent/polkitagent.h>
#include <signal.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "../common/nede-common.h"
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#define UNUSED G_GNUC_UNUSED

/* ====================================================================== */
/*  STATE                                                                 */
/* ====================================================================== */

typedef struct {
    guint               id;
    GTask              *task;          /* finished when the user is done */
    GCancellable       *cancellable;
    gulong              cancel_id;
    char               *cookie;
    GList              *identities;    /* PolkitUnixUser*, we hold a ref on each */
    PolkitIdentity     *identity;      /* the selected one (borrowed from the list) */
    PolkitAgentSession *session;
    gboolean            got_request;   /* did this session ask for anything yet? */
} Request;

typedef struct {
    GtkWidget *window, *message, *status, *entry, *login_btn, *combo;
} Ui;

static Request  *req = NULL;           /* one request at a time */
static Ui        ui;
static guint     next_id = 1;
static gboolean  gtk_started = FALSE, gtk_tried = FALSE, css_loaded = FALSE;
static GMainLoop *loop = NULL;

static void session_start(Request *r);
static void request_finish(Request *r, gboolean ok);

/* ====================================================================== */
/*  HELPERS                                                               */
/* ====================================================================== */

/* [RAM] hand freed heap pages back to the OS (glibc only) */
static gboolean trim_cb(gpointer d UNUSED) {
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
    return G_SOURCE_REMOVE;
}

/* [RAM] GTK is NOT initialised at startup: an idle agent is a plain GLib
 * process. GTK (display connection, fonts, buffers) is brought up on the
 * first authentication request only. */
static gboolean ensure_gtk(void) {
    if (gtk_tried) return gtk_started;
    gtk_tried = TRUE;
    g_setenv("NO_AT_BRIDGE", "1", FALSE);   /* no AT-SPI bridge / extra D-Bus connection */
    g_setenv("GDK_GL", "disable", FALSE);   /* no EGL/GL stack for a password box */
    nede_i18n_init();           /* loaded lazily: an idle agent stays a plain GLib process */
    gtk_disable_setlocale();
    gtk_started = gtk_init_check(NULL, NULL);
    return gtk_started;
}

static char *identity_label(PolkitIdentity *id) {
    if (POLKIT_IS_UNIX_USER(id)) {
        const char *n = polkit_unix_user_get_name(POLKIT_UNIX_USER(id));
        if (n) return g_strdup(n);
        return g_strdup_printf("uid %d", (int)polkit_unix_user_get_uid(POLKIT_UNIX_USER(id)));
    }
    return polkit_identity_to_string(id);
}

/* The current user if polkit allows it, otherwise the first entry (often root). */
static int default_identity_index(GList *ids) {
    int i = 0;
    for (GList *l = ids; l; l = l->next, i++)
        if (polkit_unix_user_get_uid(POLKIT_UNIX_USER(l->data)) == (gint)getuid())
            return i;
    return 0;
}

static void set_status(const char *text) {
    if (ui.status) gtk_label_set_text(GTK_LABEL(ui.status), text);
}

/* ====================================================================== */
/*  UI (created per request, destroyed afterwards)                        */
/* ====================================================================== */

static const char *CSS =
    "window { background: rgba(20,20,30,0.96); border: 1px solid #4a4a5a; border-radius: 16px;"
    "         font-family: 'DejaVu Sans'; }"
    "#uac-title { font-size: 16px; font-weight: bold; color: #cdd6f4; }"
    "#uac-user { font-size: 14px; color: #89b4fa; font-weight: bold; }"
    "entry { background: rgba(30,30,40,0.8); color: #cdd6f4; border: 1px solid #4a4a5a;"
    "        border-radius: 8px; padding: 8px 12px; }"
    "entry:focus { border-color: #89b4fa; }"
    "button { background: rgba(40,40,50,0.8); color: #cdd6f4; border: none; border-radius: 8px;"
    "         padding: 8px 16px; font-weight: bold; }"
    "button:hover { background: rgba(60,60,70,0.8); }"
    "#auth-btn { background: #89b4fa; color: #1a1a2e; }"
    "#auth-btn:hover { background: #a6c8ff; }"
    "#auth-btn:disabled { opacity: 0.5; }"
    "label { color: #cdd6f4; }"
    "combobox button { padding: 6px 10px; }";

static void on_login_clicked(GtkWidget *w UNUSED, gpointer d UNUSED) {
    if (!req || !req->session || !ui.entry) return;
    const char *pw = gtk_entry_get_text(GTK_ENTRY(ui.entry));
    if (!pw || !*pw) return;

    gtk_widget_set_sensitive(ui.login_btn, FALSE);
    set_status(_("Authenticating..."));
    polkit_agent_session_response(req->session, pw);   /* copies the string */
    gtk_entry_set_text(GTK_ENTRY(ui.entry), "");
}

static void on_cancel_clicked(GtkWidget *w UNUSED, gpointer d UNUSED) {
    if (req) request_finish(req, FALSE);
}

static gboolean on_delete(GtkWidget *w UNUSED, GdkEvent *e UNUSED, gpointer d UNUSED) {
    if (req) request_finish(req, FALSE);
    return TRUE;                                       /* we destroy the window ourselves */
}

static gboolean on_key(GtkWidget *w UNUSED, GdkEventKey *ev, gpointer d UNUSED) {
    if (ev->keyval == GDK_KEY_Escape && req) {
        request_finish(req, FALSE);
        return TRUE;
    }
    return FALSE;
}

static void on_identity_changed(GtkComboBox *combo, gpointer d UNUSED) {
    if (!req) return;
    gint idx = gtk_combo_box_get_active(combo);
    PolkitIdentity *id = idx >= 0 ? g_list_nth_data(req->identities, idx) : NULL;
    if (!id || id == req->identity) return;
    req->identity = id;
    set_status("");
    session_start(req);                                /* new identity -> new session */
}

static void build_ui(Request *r, const char *message) {
    if (!css_loaded) {
        GtkCssProvider *p = gtk_css_provider_new();
        gtk_css_provider_load_from_data(p, CSS, -1, NULL);
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(p);
        css_loaded = TRUE;
    }

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *win = GTK_WINDOW(ui.window);
    gtk_window_set_title(win, "NeDE UAC");
    gtk_window_set_default_size(win, 420, -1);
    gtk_window_set_position(win, GTK_WIN_POS_CENTER);
    gtk_window_set_decorated(win, FALSE);
    gtk_window_set_keep_above(win, TRUE);
    gtk_window_set_modal(win, TRUE);
    gtk_window_set_resizable(win, FALSE);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_delete), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(vbox), 25);
    gtk_container_add(GTK_CONTAINER(win), vbox);

    GtkWidget *title = gtk_label_new(_("Authentication Required"));
    gtk_widget_set_name(title, "uac-title");
    gtk_box_pack_start(GTK_BOX(vbox), title, FALSE, FALSE, 0);

    ui.message = gtk_label_new(message && *message ? message : _("Authentication is required"));
    gtk_label_set_line_wrap(GTK_LABEL(ui.message), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ui.message), 48);
    gtk_label_set_xalign(GTK_LABEL(ui.message), 0);
    gtk_widget_set_halign(ui.message, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(vbox), ui.message, FALSE, FALSE, 0);

    /* who to authenticate as: a chooser if polkit offers several, a label if one */
    int def = default_identity_index(r->identities);
    r->identity = g_list_nth_data(r->identities, def);
    if (g_list_length(r->identities) > 1) {
        ui.combo = gtk_combo_box_text_new();
        for (GList *l = r->identities; l; l = l->next) {
            char *name = identity_label(l->data);
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.combo), name);
            g_free(name);
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(ui.combo), def);     /* before connecting the handler */
        g_signal_connect(ui.combo, "changed", G_CALLBACK(on_identity_changed), NULL);
        gtk_box_pack_start(GTK_BOX(vbox), ui.combo, FALSE, FALSE, 0);
    } else {
        char *name = identity_label(r->identity);
        GtkWidget *user = gtk_label_new(name);
        g_free(name);
        gtk_widget_set_name(user, "uac-user");
        gtk_widget_set_halign(user, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(vbox), user, FALSE, FALSE, 0);
    }

    ui.entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(ui.entry), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(ui.entry), GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.entry), _("Password"));
    gtk_widget_set_size_request(ui.entry, -1, 40);
    g_signal_connect(ui.entry, "activate", G_CALLBACK(on_login_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(vbox), ui.entry, FALSE, FALSE, 0);

    ui.status = gtk_label_new("");
    gtk_widget_set_halign(ui.status, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(vbox), ui.status, FALSE, FALSE, 0);

    /* [RAM] plain text on the buttons/status: the old emoji (✅ ❌ ⏳) pulled the colour emoji font in */
    GtkWidget *btn_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel"));
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(btn_box), cancel, TRUE, TRUE, 0);

    ui.login_btn = gtk_button_new_with_label(_("Authenticate"));
    gtk_widget_set_name(ui.login_btn, "auth-btn");
    gtk_widget_set_sensitive(ui.login_btn, FALSE);              /* enabled when PAM asks for a password */
    g_signal_connect(ui.login_btn, "clicked", G_CALLBACK(on_login_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(btn_box), ui.login_btn, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), btn_box, FALSE, FALSE, 0);

    gtk_widget_show_all(ui.window);
    gtk_window_present(win);
    gtk_widget_grab_focus(ui.entry);
}

/* [RAM] the window is destroyed after every request instead of living forever */
static void destroy_ui(void) {
    if (ui.window) gtk_widget_destroy(ui.window);
    memset(&ui, 0, sizeof ui);
    g_idle_add(trim_cb, NULL);
}

/* ====================================================================== */
/*  POLKIT SESSION                                                        */
/* ====================================================================== */

static void on_request(PolkitAgentSession *s, const gchar *prompt, gboolean echo_on, gpointer d) {
    Request *r = d;
    if (r != req || s != r->session || !ui.window) return;
    r->got_request = TRUE;

    gtk_entry_set_visibility(GTK_ENTRY(ui.entry), echo_on);
    gtk_entry_set_text(GTK_ENTRY(ui.entry), "");
    if (prompt && *prompt) {
        char *p = g_strstrip(g_strdup(prompt));            /* PAM sends "Password: " */
        size_t n = strlen(p);
        if (n && p[n - 1] == ':') p[n - 1] = '\0';
        gtk_entry_set_placeholder_text(GTK_ENTRY(ui.entry), g_strstrip(p));
        g_free(p);
    }
    gtk_widget_set_sensitive(ui.login_btn, TRUE);
    gtk_widget_grab_focus(ui.entry);
}

static gboolean restart_idle(gpointer p) {
    if (req && req->id == GPOINTER_TO_UINT(p)) session_start(req);
    return G_SOURCE_REMOVE;
}

static void on_completed(PolkitAgentSession *s, gboolean gained, gpointer d) {
    Request *r = d;
    if (r != req || s != r->session) return;

    if (gained) {
        request_finish(r, TRUE);
        return;
    }
    if (!ui.window) return;
    gtk_entry_set_text(GTK_ENTRY(ui.entry), "");

    if (r->got_request) {
        /* wrong password: this session is spent, open a fresh one for the retry */
        set_status(_("Authentication failed. Try again."));
        g_idle_add(restart_idle, GUINT_TO_POINTER(r->id));
    } else {
        /* it failed before asking for anything (helper missing, PAM error):
         * retrying automatically would just loop, so let the user cancel */
        set_status(_("Authentication could not be started."));
        gtk_widget_set_sensitive(ui.login_btn, FALSE);
    }
}

static void on_show_text(PolkitAgentSession *s, const gchar *text, gpointer d) {
    Request *r = d;
    if (r == req && s == r->session) set_status(text);
}

static void session_stop(Request *r) {
    if (!r->session) return;
    g_signal_handlers_disconnect_by_data(r->session, r);   /* no callbacks after this */
    polkit_agent_session_cancel(r->session);
    g_object_unref(r->session);
    r->session = NULL;
}

static void session_start(Request *r) {
    session_stop(r);
    r->got_request = FALSE;
    if (ui.window) {
        gtk_entry_set_text(GTK_ENTRY(ui.entry), "");
        gtk_widget_set_sensitive(ui.login_btn, FALSE);
    }

    r->session = polkit_agent_session_new(r->identity, r->cookie);
    g_signal_connect(r->session, "request", G_CALLBACK(on_request), r);
    g_signal_connect(r->session, "completed", G_CALLBACK(on_completed), r);
    g_signal_connect(r->session, "show-error", G_CALLBACK(on_show_text), r);
    g_signal_connect(r->session, "show-info", G_CALLBACK(on_show_text), r);
    polkit_agent_session_initiate(r->session);
}

/* ====================================================================== */
/*  REQUEST LIFECYCLE                                                     */
/* ====================================================================== */

/* The one place where polkitd gets its answer. */
static void request_finish(Request *r, gboolean ok) {
    if (r->cancel_id) {
        g_cancellable_disconnect(r->cancellable, r->cancel_id);
        r->cancel_id = 0;
    }
    session_stop(r);

    if (ok)
        g_task_return_boolean(r->task, TRUE);
    else
        g_task_return_new_error(r->task, POLKIT_ERROR, POLKIT_ERROR_CANCELLED,
                                "Authentication cancelled");
    g_object_unref(r->task);

    g_clear_object(&r->cancellable);
    g_list_free_full(r->identities, g_object_unref);
    g_free(r->cookie);
    if (req == r) req = NULL;
    g_free(r);

    destroy_ui();
}

/* polkitd withdrew the request (the program that asked has gone). The signal can
 * arrive from inside the cancellable, so the real work is done from an idle. */
static gboolean cancel_idle(gpointer p) {
    if (req && req->id == GPOINTER_TO_UINT(p)) request_finish(req, FALSE);
    return G_SOURCE_REMOVE;
}

static void on_cancellable(GCancellable *c UNUSED, gpointer p) {
    g_idle_add(cancel_idle, p);
}

/* ====================================================================== */
/*  LISTENER                                                              */
/* ====================================================================== */

typedef struct _NedeUacListener NedeUacListener;
typedef struct _NedeUacListenerClass NedeUacListenerClass;
struct _NedeUacListener { PolkitAgentListener parent_instance; };
struct _NedeUacListenerClass { PolkitAgentListenerClass parent_class; };

G_DEFINE_TYPE(NedeUacListener, nede_uac_listener, POLKIT_AGENT_TYPE_LISTENER)

static void nede_uac_listener_initiate_authentication(
        PolkitAgentListener *listener,
        const gchar         *action_id UNUSED,
        const gchar         *message,
        const gchar         *icon_name UNUSED,
        PolkitDetails       *details UNUSED,
        const gchar         *cookie,
        GList               *identities,
        GCancellable        *cancellable,
        GAsyncReadyCallback  callback,
        gpointer             user_data) {

    GTask *task = g_task_new(listener, cancellable, callback, user_data);

    if (req) {
        g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_FAILED,
                                "Another authentication is already in progress");
        g_object_unref(task);
        return;
    }
    if (!ensure_gtk()) {
        g_task_return_new_error(task, POLKIT_ERROR, POLKIT_ERROR_FAILED,
                                "Cannot open a display for the authentication dialog");
        g_object_unref(task);
        return;
    }

    Request *r = g_new0(Request, 1);
    r->id = next_id++;
    r->task = task;                                        /* the reference is ours until request_finish */
    r->cookie = g_strdup(cookie);
    for (GList *l = identities; l; l = l->next)
        if (POLKIT_IS_UNIX_USER(l->data))
            r->identities = g_list_append(r->identities, g_object_ref(l->data));

    if (g_getenv("NEDEUAC_DEBUG")) {                       /* diagnostics: never prints the cookie */
        for (GList *l = identities; l; l = l->next) {
            char *s = polkit_identity_to_string(l->data);
            g_printerr("nedeuac: polkit offers %s\n", s);
            g_free(s);
        }
    }

    if (!r->identities) {
        req = r;                                           /* request_finish expects to own it */
        request_finish(r, FALSE);
        return;
    }

    req = r;
    build_ui(r, message);
    session_start(r);

    if (cancellable) {
        r->cancellable = g_object_ref(cancellable);
        r->cancel_id = g_cancellable_connect(cancellable, G_CALLBACK(on_cancellable),
                                             GUINT_TO_POINTER(r->id), NULL);
    }
    /* NOTE: no g_task_return_* here. The task finishes in request_finish(). */
}

static gboolean nede_uac_listener_initiate_authentication_finish(
        PolkitAgentListener *listener UNUSED, GAsyncResult *res, GError **error) {
    return g_task_propagate_boolean(G_TASK(res), error);
}

static void nede_uac_listener_class_init(NedeUacListenerClass *klass) {
    PolkitAgentListenerClass *lc = POLKIT_AGENT_LISTENER_CLASS(klass);
    lc->initiate_authentication = nede_uac_listener_initiate_authentication;
    lc->initiate_authentication_finish = nede_uac_listener_initiate_authentication_finish;
}

static void nede_uac_listener_init(NedeUacListener *l UNUSED) {}

/* ====================================================================== */
/*  MAIN                                                                  */
/* ====================================================================== */

static gboolean on_signal(gpointer d UNUSED) {
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(void) {
    /* [RAM] glibc allocator: single arena, big blocks go straight back to the OS */
#if defined(__GLIBC__)
    mallopt(M_ARENA_MAX, 1);
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    mallopt(M_TRIM_THRESHOLD, 256 * 1024);
#endif

    GError *error = NULL;
    PolkitSubject *subject = polkit_unix_session_new_for_process_sync(getpid(), NULL, &error);
    if (!subject) {
        g_printerr("nedeuac: cannot find the session of this process: %s\n",
                   error ? error->message : "?");
        g_clear_error(&error);
        return 1;
    }

    PolkitAgentListener *listener = g_object_new(nede_uac_listener_get_type(), NULL);
    gpointer handle = polkit_agent_listener_register(listener, POLKIT_AGENT_REGISTER_FLAGS_NONE,
                                                     subject, NULL, NULL, &error);
    if (!handle) {
        g_printerr("nedeuac: failed to register as polkit agent: %s\n", error ? error->message : "?");
        g_clear_error(&error);
        return 1;
    }
    g_print("NeDE UAC agent registered\n");

    /* GLib main loop only: GTK is started on demand (see ensure_gtk) */
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGTERM, on_signal, NULL);
    g_unix_signal_add(SIGINT, on_signal, NULL);
    g_main_loop_run(loop);

    if (req) request_finish(req, FALSE);
    polkit_agent_listener_unregister(handle);
    g_object_unref(listener);
    g_object_unref(subject);
    g_main_loop_unref(loop);
    return 0;
}
