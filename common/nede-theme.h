/*
 * nede-theme.h — installed themes and the GTK settings.ini, for NeDE Settings.
 * GLib only (no GTK), so it can be tested on its own.
 */
#ifndef NEDE_THEME_H
#define NEDE_THEME_H

#include <glib.h>
#include "nede-common.h"
#include "nede-rcxml.h"

/* case-insensitive, and the same in every locale (the list must not reshuffle between systems) */
static inline gint nede_theme_cmp(gconstpointer a, gconstpointer b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    gint c = g_ascii_strcasecmp(x, y);
    return c ? c : g_strcmp0(x, y);
}

/*
 * Names of the installed themes that contain `probe` (e.g. "gtk-3.0/gtk.css" for GTK themes,
 * "openbox-3/themerc" for window themes). Sorted, without duplicates (the user's own themes win),
 * names that cannot be written safely into XML / ini files are left out.
 * Free with g_ptr_array_unref().
 */
static inline GPtrArray *nede_theme_list(const char *probe) {
    GPtrArray *dirs = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(dirs, g_build_filename(g_get_user_data_dir(), "themes", NULL));
    g_ptr_array_add(dirs, g_build_filename(g_get_home_dir(), ".themes", NULL));
    for (const char *const *d = g_get_system_data_dirs(); d && *d; d++)
        g_ptr_array_add(dirs, g_build_filename(*d, "themes", NULL));

    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);   /* keys belong to `names` */
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < dirs->len; i++) {
        GDir *dir = g_dir_open(g_ptr_array_index(dirs, i), 0, NULL);
        if (!dir) continue;
        const char *n;
        while ((n = g_dir_read_name(dir))) {
            if (g_hash_table_contains(seen, n) || !nede_rcxml_name_ok(n)) continue;
            char *f = g_build_filename(g_ptr_array_index(dirs, i), n, probe, NULL);
            gboolean ok = g_file_test(f, G_FILE_TEST_IS_REGULAR);
            g_free(f);
            if (!ok) continue;
            char *dup = g_strdup(n);
            g_hash_table_add(seen, dup);
            g_ptr_array_add(names, dup);
        }
        g_dir_close(dir);
    }
    g_hash_table_destroy(seen);
    g_ptr_array_unref(dirs);
    g_ptr_array_sort(names, nede_theme_cmp);
    return names;
}

/* ---------------------------------------------------------------- */
/*  ~/.config/gtk-3.0/settings.ini and gtk-4.0/settings.ini          */
/* ---------------------------------------------------------------- */

static inline char *nede_gtk_ini_path(int major) {
    char *dir = g_strdup_printf("gtk-%d.0", major);
    char *p = g_build_filename(g_get_user_config_dir(), dir, "settings.ini", NULL);
    g_free(dir);
    return p;
}

/* index of the "[Settings]" line, adding it at the top when the file has none */
static inline guint nede_gtk_ini_section(NedeLineFile *lf) {
    for (guint i = 0; i < lf->lines->len; i++) {
        char *t = g_strstrip(g_strdup(g_ptr_array_index(lf->lines, i)));
        gboolean hit = !g_strcmp0(t, "[Settings]");
        g_free(t);
        if (hit) return i;
    }
    g_ptr_array_insert(lf->lines, 0, g_strdup("[Settings]"));
    return 0;
}

/* set a key: replace it in place, or add it right below [Settings] (keeps other sections intact) */
static inline void nede_gtk_ini_set(NedeLineFile *lf, const char *key, const char *value) {
    guint hdr = nede_gtk_ini_section(lf);
    char *cur = nede_lf_get(lf, key, '=');
    if (cur) {
        nede_lf_set(lf, key, '=', value);
    } else {
        g_ptr_array_insert(lf->lines, (gint)hdr + 1, g_strdup_printf("%s=%s", key, value));
    }
    g_free(cur);
}

/* current gtk-theme-name of GTK 3, or NULL when none is set */
static inline char *nede_gtk_theme_get(void) {
    char *p = nede_gtk_ini_path(3);
    NedeLineFile *lf = nede_lf_load(p);
    g_free(p);
    char *v = nede_lf_get(lf, "gtk-theme-name", '=');
    nede_lf_free(lf);
    if (v && !*v) { g_free(v); v = NULL; }
    return v;
}

/* gtk-application-prefer-dark-theme of GTK 3: 1 / 0, or -1 when not set */
static inline int nede_gtk_dark_get(void) {
    char *p = nede_gtk_ini_path(3);
    NedeLineFile *lf = nede_lf_load(p);
    g_free(p);
    char *v = nede_lf_get(lf, "gtk-application-prefer-dark-theme", '=');
    nede_lf_free(lf);
    int r = !v ? -1 : (!g_ascii_strcasecmp(v, "1") || !g_ascii_strcasecmp(v, "true")) ? 1 : 0;
    g_free(v);
    return r;
}

/*
 * Write the theme name (NULL or "" = remove the key, i.e. the default theme) and the dark-variant
 * flag (-1 = leave as it is) into the settings.ini of GTK 3 and GTK 4.
 */
static inline gboolean nede_gtk_settings_store(const char *theme, int dark) {
    gboolean ok = TRUE;
    for (int major = 3; major <= 4; major++) {
        char *p = nede_gtk_ini_path(major);
        NedeLineFile *lf = nede_lf_load(p);
        g_free(p);
        if (theme && *theme) nede_gtk_ini_set(lf, "gtk-theme-name", theme);
        else                 nede_lf_unset(lf, "gtk-theme-name", '=');
        if (dark >= 0) nede_gtk_ini_set(lf, "gtk-application-prefer-dark-theme", dark ? "1" : "0");
        ok = nede_lf_save(lf) && ok;
        nede_lf_free(lf);
    }
    return ok;
}

#endif /* NEDE_THEME_H */
