/*
 * nede-common.h — code shared by NeDE Settings, NeDE OSD and (later) the
 * rest of the DE. Header-only, depends on GLib only.
 *
 *   - ~/.config/nede/nede.conf   (GKeyFile) — settings of NeDE itself
 *   - translations: a tiny reader for standard gettext .mo catalogues that
 *     does NOT depend on the system locale (so the language chosen in
 *     NeDE Settings works even if that locale was never generated)
 *   - the schema of the [OSD] section, so Settings and OSD can't drift apart
 *
 * Usage in a GTK program (order matters):
 *
 *     nede_i18n_init();        // reads [General] language, loads the catalogue
 *     gtk_disable_setlocale(); // we already called setlocale() ourselves
 *     gtk_init(&argc, &argv);
 *
 * To make a string translatable wrap it in _("...") (translated at runtime)
 * or N_("...") (only marked, translate later with _() at the point of use).
 */

#ifndef NEDE_COMMON_H
#define NEDE_COMMON_H

#include <glib.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <string.h>

#ifndef LOCALEDIR
#define LOCALEDIR "/usr/local/share/locale"
#endif
#ifndef NEDE_VERSION
#define NEDE_VERSION "0.3.1"
#endif

#define NEDE_GETTEXT_DOMAIN "nede"

#define _(s)  nede_tr(s)
#define N_(s) (s)

/* ====================================================================== */
/*  LANGUAGES                                                             */
/* ====================================================================== */

/* To add a language: add a line here, add po/<code>.po, add <code> to
 * LINGUAS in po/Makefile. The name is shown in its own language. */
typedef struct { const char *code; const char *name; } NedeLang;

static const NedeLang NEDE_LANGS[] = {
    { "en",    "English"    },
    { "ru",    "Русский"    },
    { "uk",    "Українська" },
    { "de",    "Deutsch"    },
    { "zh_CN", "简体中文"      },
    { NULL, NULL }
};

/* ====================================================================== */
/*  CONFIG FILE                                                           */
/* ====================================================================== */

static inline char *nede_config_dir(void) {
    return g_build_filename(g_get_user_config_dir(), "nede", NULL);
}

static inline char *nede_config_file(void) {
    return g_build_filename(g_get_user_config_dir(), "nede", "nede.conf", NULL);
}

/* Never returns NULL; a missing or broken file gives an empty key file. */
static inline GKeyFile *nede_config_load(void) {
    GKeyFile *kf = g_key_file_new();
    char *path = nede_config_file();
    g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_free(path);
    return kf;
}

static inline gboolean nede_config_save(GKeyFile *kf) {
    char *dir = nede_config_dir();
    char *path = nede_config_file();
    gsize len = 0;
    char *data = g_key_file_to_data(kf, &len, NULL);
    gboolean ok = (g_mkdir_with_parents(dir, 0755) == 0) &&
                  g_file_set_contents(path, data, (gssize)len, NULL);
    g_free(data); g_free(path); g_free(dir);
    return ok;
}

static inline char *nede_cfg_str(GKeyFile *kf, const char *grp, const char *key,
                                 const char *def) {
    char *v = g_key_file_get_string(kf, grp, key, NULL);
    return v ? v : g_strdup(def);
}

static inline int nede_cfg_int(GKeyFile *kf, const char *grp, const char *key, int def) {
    GError *e = NULL;
    int v = g_key_file_get_integer(kf, grp, key, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

static inline gboolean nede_cfg_bool(GKeyFile *kf, const char *grp, const char *key,
                                     gboolean def) {
    GError *e = NULL;
    gboolean v = g_key_file_get_boolean(kf, grp, key, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}

/* ====================================================================== */
/*  I18N                                                                  */
/* ====================================================================== */

static GHashTable *nede_catalog = NULL;   /* msgid -> msgstr, NULL = English */

static inline guint32 nede_rd32(const unsigned char *p, gboolean swap) {
    guint32 v;
    memcpy(&v, p, 4);
    return swap ? GUINT32_SWAP_LE_BE(v) : v;
}

/* Loads a binary .mo file (as produced by msgfmt). Plural forms are not
 * supported (NeDE doesn't use them). Returns FALSE if unusable. */
static inline gboolean nede_catalog_load(const char *path) {
    char *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, NULL)) return FALSE;

    const unsigned char *d = (const unsigned char *)data;
    gboolean swap = FALSE, ok = FALSE;
    if (len >= 28) {
        guint32 magic;
        memcpy(&magic, d, 4);
        if (magic == 0x950412deU || magic == 0xde120495U) {
            swap = (magic == 0xde120495U);
            guint32 n = nede_rd32(d + 8, swap);
            guint32 orig = nede_rd32(d + 12, swap), trans = nede_rd32(d + 16, swap);
            if ((guint64)orig + (guint64)n * 8 <= len && (guint64)trans + (guint64)n * 8 <= len) {
                GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
                for (guint32 i = 0; i < n; i++) {
                    guint32 l1 = nede_rd32(d + orig + 8 * i, swap),
                            o1 = nede_rd32(d + orig + 8 * i + 4, swap);
                    guint32 l2 = nede_rd32(d + trans + 8 * i, swap),
                            o2 = nede_rd32(d + trans + 8 * i + 4, swap);
                    if ((guint64)o1 + l1 >= len || (guint64)o2 + l2 >= len) continue;
                    if (l1 == 0 || l2 == 0) continue;           /* header / untranslated */
                    g_hash_table_insert(t, g_strndup(data + o1, l1), g_strndup(data + o2, l2));
                }
                if (nede_catalog) g_hash_table_destroy(nede_catalog);
                nede_catalog = t;
                ok = TRUE;
            }
        }
    }
    g_free(data);
    return ok;
}

static inline const char *nede_tr(const char *msgid) G_GNUC_FORMAT(1);
static inline const char *nede_tr(const char *msgid) {
    if (nede_catalog) {
        const char *t = g_hash_table_lookup(nede_catalog, msgid);
        if (t) return t;
    }
    return msgid;
}

static inline gboolean nede_lang_name_ok(const char *s) {
    if (!s || !*s || strlen(s) > 15) return FALSE;
    for (; *s; s++)
        if (!(g_ascii_isalnum(*s) || *s == '_')) return FALSE;
    return TRUE;
}

/* Language from the environment ("ru_RU.UTF-8" -> "ru_RU"), or NULL for
 * C/POSIX/unset. */
static inline char *nede_detect_lang(void) {
    static const char *vars[] = { "LC_ALL", "LC_MESSAGES", "LANGUAGE", "LANG", NULL };
    for (int i = 0; vars[i]; i++) {
        const char *v = g_getenv(vars[i]);
        if (!v || !*v) continue;
        char **list = g_strsplit(v, ":", 2);           /* LANGUAGE may be a list */
        char *l = g_strdup(list[0]);
        g_strfreev(list);
        char *cut = strpbrk(l, ".@");
        if (cut) *cut = '\0';
        if (!*l || g_strcmp0(l, "C") == 0 || g_strcmp0(l, "POSIX") == 0) { g_free(l); return NULL; }
        return l;
    }
    return NULL;
}

static inline gboolean nede_try_lang(const char *dir, const char *lang) {
    if (!nede_lang_name_ok(lang) || g_strcmp0(lang, "en") == 0) return FALSE;
    char *path = g_build_filename(dir, lang, "LC_MESSAGES", NEDE_GETTEXT_DOMAIN ".mo", NULL);
    gboolean ok = nede_catalog_load(path);
    g_free(path);
    return ok;
}

/* Reads [General] language ("auto" or a code from NEDE_LANGS) and loads the
 * catalogue. "auto" follows the environment (ru_RU -> ru_RU, then ru).
 * English is the built-in source language: no catalogue is loaded for it. */
static inline void nede_i18n_init(void) {
    setlocale(LC_ALL, "");

    GKeyFile *kf = nede_config_load();
    char *lang = nede_cfg_str(kf, "General", "language", "auto");
    g_key_file_free(kf);

    if (g_strcmp0(lang, "auto") == 0) {
        g_free(lang);
        lang = nede_detect_lang();
    } else {
        gboolean known = FALSE;                         /* only codes we ship */
        for (const NedeLang *l = NEDE_LANGS; l->code; l++)
            if (g_strcmp0(l->code, lang) == 0) { known = TRUE; break; }
        if (!known) { g_free(lang); lang = NULL; }
    }
    if (!lang) return;

    const char *dir = g_getenv("NEDE_LOCALEDIR");       /* handy for development */
    if (!dir) dir = LOCALEDIR;
    if (!nede_try_lang(dir, lang)) {
        char *base = g_strdup(lang);
        char *us = strchr(base, '_');
        if (us) { *us = '\0'; nede_try_lang(dir, base); }
        g_free(base);
    }
    g_free(lang);
}

/* ====================================================================== */
/*  OSD CONFIG  ([OSD] section of nede.conf)                              */
/* ====================================================================== */

typedef struct { const char *id; const char *label; } NedeOsdPosition;

static const NedeOsdPosition NEDE_OSD_POSITIONS[] = {
    { "bottom",       N_("Bottom center") },
    { "top",          N_("Top center")    },
    { "center",       N_("Center")        },
    { "bottom-left",  N_("Bottom left")   },
    { "bottom-right", N_("Bottom right")  },
    { "top-left",     N_("Top left")      },
    { "top-right",    N_("Top right")     },
    { NULL, NULL }
};

typedef struct {
    gboolean enabled;
    gboolean show_percent;
    char    *position;          /* owned, one of NEDE_OSD_POSITIONS ids */
    int      timeout;           /* ms, 300..10000                       */
    int      size;              /* 0 small, 1 medium, 2 large           */
    int      volume_step;       /* %, 1..25                             */
    int      brightness_step;   /* %, 1..25                             */
    int      max_volume;        /* %, 100..150                          */
} NedeOsdConfig;

#define NEDE_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

static inline gboolean nede_osd_position_valid(const char *id) {
    for (const NedeOsdPosition *p = NEDE_OSD_POSITIONS; p->id; p++)
        if (g_strcmp0(p->id, id) == 0) return TRUE;
    return FALSE;
}

static inline void nede_osd_config_defaults(NedeOsdConfig *c) {
    c->enabled = TRUE;
    c->show_percent = TRUE;
    c->position = g_strdup("bottom");
    c->timeout = 1500;
    c->size = 1;
    c->volume_step = 5;
    c->brightness_step = 5;
    c->max_volume = 100;
}

static inline void nede_osd_config_clear(NedeOsdConfig *c) {
    g_free(c->position);
    c->position = NULL;
}

/* Fills *c (any previous c->position is NOT freed — call _clear first if the
 * struct was used before). Out-of-range values are clamped. */
static inline void nede_osd_config_load(GKeyFile *kf, NedeOsdConfig *c) {
    c->enabled      = nede_cfg_bool(kf, "OSD", "enabled", TRUE);
    c->show_percent = nede_cfg_bool(kf, "OSD", "show_percent", TRUE);
    c->position     = nede_cfg_str(kf, "OSD", "position", "bottom");
    if (!nede_osd_position_valid(c->position)) {
        g_free(c->position);
        c->position = g_strdup("bottom");
    }
    c->timeout         = NEDE_CLAMP(nede_cfg_int(kf, "OSD", "timeout", 1500), 300, 10000);
    c->size            = NEDE_CLAMP(nede_cfg_int(kf, "OSD", "size", 1), 0, 2);
    c->volume_step     = NEDE_CLAMP(nede_cfg_int(kf, "OSD", "volume_step", 5), 1, 25);
    c->brightness_step = NEDE_CLAMP(nede_cfg_int(kf, "OSD", "brightness_step", 5), 1, 25);
    c->max_volume      = NEDE_CLAMP(nede_cfg_int(kf, "OSD", "max_volume", 100), 100, 150);
}

static inline void nede_osd_config_store(GKeyFile *kf, const NedeOsdConfig *c) {
    g_key_file_set_boolean(kf, "OSD", "enabled", c->enabled);
    g_key_file_set_boolean(kf, "OSD", "show_percent", c->show_percent);
    g_key_file_set_string (kf, "OSD", "position",
                           nede_osd_position_valid(c->position) ? c->position : "bottom");
    g_key_file_set_integer(kf, "OSD", "timeout",         NEDE_CLAMP(c->timeout, 300, 10000));
    g_key_file_set_integer(kf, "OSD", "size",            NEDE_CLAMP(c->size, 0, 2));
    g_key_file_set_integer(kf, "OSD", "volume_step",     NEDE_CLAMP(c->volume_step, 1, 25));
    g_key_file_set_integer(kf, "OSD", "brightness_step", NEDE_CLAMP(c->brightness_step, 1, 25));
    g_key_file_set_integer(kf, "OSD", "max_volume",      NEDE_CLAMP(c->max_volume, 100, 150));
}

/* ====================================================================== */
/*  KEY/VALUE TEXT FILES (themerc-override, environment)                  */
/* ====================================================================== */

/* Edits "key: value" / "KEY=value" files in place: only the keys we touch
 * change, comments and unrelated lines of the user are preserved. */
typedef struct { GPtrArray *lines; char *path; } NedeLineFile;

static inline NedeLineFile *nede_lf_load(const char *path) {
    NedeLineFile *lf = g_new0(NedeLineFile, 1);
    lf->path = g_strdup(path);
    lf->lines = g_ptr_array_new_with_free_func(g_free);
    char *content = NULL;
    if (g_file_get_contents(path, &content, NULL, NULL)) {
        char **parts = g_strsplit(content, "\n", -1);
        guint n = g_strv_length(parts);
        if (n > 0 && parts[n - 1][0] == '\0') n--;      /* trailing newline */
        for (guint i = 0; i < n; i++) g_ptr_array_add(lf->lines, g_strdup(parts[i]));
        g_strfreev(parts);
        g_free(content);
    }
    return lf;
}

static inline void nede_lf_free(NedeLineFile *lf) {
    if (!lf) return;
    g_ptr_array_free(lf->lines, TRUE);
    g_free(lf->path);
    g_free(lf);
}

static inline gboolean nede_lf_match(const char *line, const char *key, char sep,
                                     const char **value) {
    while (*line == ' ' || *line == '\t') line++;
    gsize kl = strlen(key);
    if (strncmp(line, key, kl) != 0) return FALSE;
    const char *p = line + kl;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != sep) return FALSE;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    *value = p;
    return TRUE;
}

/* Newly allocated value, or NULL if the key is not present. */
static inline char *nede_lf_get(NedeLineFile *lf, const char *key, char sep) {
    for (guint i = 0; i < lf->lines->len; i++) {
        const char *v;
        if (nede_lf_match(g_ptr_array_index(lf->lines, i), key, sep, &v))
            return g_strstrip(g_strdup(v));
    }
    return NULL;
}

static inline void nede_lf_set(NedeLineFile *lf, const char *key, char sep,
                               const char *value) {
    char *line = g_strdup_printf("%s%c%s%s", key, sep, sep == ':' ? " " : "", value);
    for (guint i = 0; i < lf->lines->len; i++) {
        const char *v;
        if (nede_lf_match(g_ptr_array_index(lf->lines, i), key, sep, &v)) {
            g_free(lf->lines->pdata[i]);
            lf->lines->pdata[i] = line;
            return;
        }
    }
    g_ptr_array_add(lf->lines, line);
}

static inline void nede_lf_unset(NedeLineFile *lf, const char *key, char sep) {
    for (guint i = 0; i < lf->lines->len; ) {
        const char *v;
        if (nede_lf_match(g_ptr_array_index(lf->lines, i), key, sep, &v))
            g_ptr_array_remove_index(lf->lines, i);
        else
            i++;
    }
}

static inline gboolean nede_lf_save(NedeLineFile *lf) {
    char *dir = g_path_get_dirname(lf->path);
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < lf->lines->len; i++) {
        g_string_append(s, g_ptr_array_index(lf->lines, i));
        g_string_append_c(s, '\n');
    }
    gboolean ok = (g_mkdir_with_parents(dir, 0755) == 0) &&
                  g_file_set_contents(lf->path, s->str, (gssize)s->len, NULL);
    g_string_free(s, TRUE);
    g_free(dir);
    return ok;
}

/* ====================================================================== */
/*  PANEL CONFIG  ([Panel] section of nede.conf)                          */
/* ====================================================================== */

typedef struct {
    char    *position;          /* "bottom" | "top"                       */
    int      height;            /* px, 24..64                             */
    gboolean clock_24h;
    gboolean clock_seconds;
    gboolean clock_date;        /* weekday + date before the time         */
    gboolean show_volume, show_battery, show_network;
} NedePanelConfig;

static inline void nede_panel_config_defaults(NedePanelConfig *c) {
    c->position = g_strdup("bottom");
    c->height = 28;
    c->clock_24h = TRUE;
    c->clock_seconds = FALSE;
    c->clock_date = FALSE;
    c->show_volume = c->show_battery = c->show_network = TRUE;
}

static inline void nede_panel_config_clear(NedePanelConfig *c) {
    g_free(c->position);
    c->position = NULL;
}

/* Fills *c; any previous c->position is NOT freed. */
static inline void nede_panel_config_load(GKeyFile *kf, NedePanelConfig *c) {
    c->position = nede_cfg_str(kf, "Panel", "position", "bottom");
    if (g_strcmp0(c->position, "top") != 0 && g_strcmp0(c->position, "bottom") != 0) {
        g_free(c->position);
        c->position = g_strdup("bottom");
    }
    c->height        = NEDE_CLAMP(nede_cfg_int(kf, "Panel", "height", 28), 24, 64);
    c->clock_24h     = nede_cfg_bool(kf, "Panel", "clock_24h", TRUE);
    c->clock_seconds = nede_cfg_bool(kf, "Panel", "clock_seconds", FALSE);
    c->clock_date    = nede_cfg_bool(kf, "Panel", "clock_date", FALSE);
    c->show_volume   = nede_cfg_bool(kf, "Panel", "show_volume", TRUE);
    c->show_battery  = nede_cfg_bool(kf, "Panel", "show_battery", TRUE);
    c->show_network  = nede_cfg_bool(kf, "Panel", "show_network", TRUE);
}

static inline void nede_panel_config_store(GKeyFile *kf, const NedePanelConfig *c) {
    g_key_file_set_string (kf, "Panel", "position",
                           g_strcmp0(c->position, "top") == 0 ? "top" : "bottom");
    g_key_file_set_integer(kf, "Panel", "height", NEDE_CLAMP(c->height, 24, 64));
    g_key_file_set_boolean(kf, "Panel", "clock_24h", c->clock_24h);
    g_key_file_set_boolean(kf, "Panel", "clock_seconds", c->clock_seconds);
    g_key_file_set_boolean(kf, "Panel", "clock_date", c->clock_date);
    g_key_file_set_boolean(kf, "Panel", "show_volume", c->show_volume);
    g_key_file_set_boolean(kf, "Panel", "show_battery", c->show_battery);
    g_key_file_set_boolean(kf, "Panel", "show_network", c->show_network);
}

/* ====================================================================== */
/*  DESKTOP CONFIG  ([Desktop] section of nede.conf)                      */
/* ====================================================================== */

/* swaybg -m values. "solid_color" paints wallpaper_color only. */
typedef struct { const char *id; const char *label; } NedeWallMode;

static const NedeWallMode NEDE_WALL_MODES[] = {
    { "fill",        N_("Fill")        },
    { "fit",         N_("Fit")         },
    { "stretch",     N_("Stretch")     },
    { "center",      N_("Center")      },
    { "tile",        N_("Tile")        },
    { "solid_color", N_("Solid color") },
    { NULL, NULL }
};

typedef struct {
    gboolean show_icons;        /* .desktop files from ~/Desktop          */
    gboolean show_trash;
    gboolean show_labels;
    int      icon_size;         /* px, 32..128                            */
    int      columns;           /* 1..8                                   */
    char    *label_color;       /* "#rrggbb"                              */
    char    *wallpaper;         /* path, "" = system default              */
    char    *wallpaper_mode;    /* one of NEDE_WALL_MODES                 */
    char    *wallpaper_color;   /* "#rrggbb", background / solid colour   */
} NedeDesktopConfig;

/* "#rgb" / "#rrggbb" only: the value ends up in CSS and on a command line */
static inline gboolean nede_hex_color_valid(const char *s) {
    if (!s || s[0] != '#') return FALSE;
    gsize n = strlen(s);
    if (n != 4 && n != 7) return FALSE;
    for (gsize i = 1; i < n; i++)
        if (!g_ascii_isxdigit(s[i])) return FALSE;
    return TRUE;
}

static inline gboolean nede_wall_mode_valid(const char *id) {
    for (const NedeWallMode *m = NEDE_WALL_MODES; m->id; m++)
        if (g_strcmp0(m->id, id) == 0) return TRUE;
    return FALSE;
}

static inline void nede_desktop_config_defaults(NedeDesktopConfig *c) {
    c->show_icons = c->show_trash = c->show_labels = TRUE;
    c->icon_size = 64;
    c->columns = 4;
    c->label_color = g_strdup("#cdd6f4");
    c->wallpaper = g_strdup("");
    c->wallpaper_mode = g_strdup("fill");
    c->wallpaper_color = g_strdup("#113344");
}

static inline void nede_desktop_config_clear(NedeDesktopConfig *c) {
    g_free(c->label_color);     c->label_color = NULL;
    g_free(c->wallpaper);       c->wallpaper = NULL;
    g_free(c->wallpaper_mode);  c->wallpaper_mode = NULL;
    g_free(c->wallpaper_color); c->wallpaper_color = NULL;
}

/* Fills *c; any previous strings are NOT freed. */
static inline void nede_desktop_config_load(GKeyFile *kf, NedeDesktopConfig *c) {
    c->show_icons  = nede_cfg_bool(kf, "Desktop", "show_icons", TRUE);
    c->show_trash  = nede_cfg_bool(kf, "Desktop", "show_trash", TRUE);
    c->show_labels = nede_cfg_bool(kf, "Desktop", "show_labels", TRUE);
    c->icon_size   = NEDE_CLAMP(nede_cfg_int(kf, "Desktop", "icon_size", 64), 32, 128);
    c->columns     = NEDE_CLAMP(nede_cfg_int(kf, "Desktop", "columns", 4), 1, 8);
    c->label_color = nede_cfg_str(kf, "Desktop", "label_color", "#cdd6f4");
    if (!nede_hex_color_valid(c->label_color)) { g_free(c->label_color); c->label_color = g_strdup("#cdd6f4"); }
    c->wallpaper = nede_cfg_str(kf, "Desktop", "wallpaper", "");
    c->wallpaper_mode = nede_cfg_str(kf, "Desktop", "wallpaper_mode", "fill");
    if (!nede_wall_mode_valid(c->wallpaper_mode)) { g_free(c->wallpaper_mode); c->wallpaper_mode = g_strdup("fill"); }
    c->wallpaper_color = nede_cfg_str(kf, "Desktop", "wallpaper_color", "#113344");
    if (!nede_hex_color_valid(c->wallpaper_color)) { g_free(c->wallpaper_color); c->wallpaper_color = g_strdup("#113344"); }
}

static inline void nede_desktop_config_store(GKeyFile *kf, const NedeDesktopConfig *c) {
    g_key_file_set_boolean(kf, "Desktop", "show_icons", c->show_icons);
    g_key_file_set_boolean(kf, "Desktop", "show_trash", c->show_trash);
    g_key_file_set_boolean(kf, "Desktop", "show_labels", c->show_labels);
    g_key_file_set_integer(kf, "Desktop", "icon_size", NEDE_CLAMP(c->icon_size, 32, 128));
    g_key_file_set_integer(kf, "Desktop", "columns", NEDE_CLAMP(c->columns, 1, 8));
    g_key_file_set_string (kf, "Desktop", "label_color",
                           nede_hex_color_valid(c->label_color) ? c->label_color : "#cdd6f4");
    g_key_file_set_string (kf, "Desktop", "wallpaper", c->wallpaper ? c->wallpaper : "");
    g_key_file_set_string (kf, "Desktop", "wallpaper_mode",
                           nede_wall_mode_valid(c->wallpaper_mode) ? c->wallpaper_mode : "fill");
    g_key_file_set_string (kf, "Desktop", "wallpaper_color",
                           nede_hex_color_valid(c->wallpaper_color) ? c->wallpaper_color : "#113344");
}

#endif /* NEDE_COMMON_H */
