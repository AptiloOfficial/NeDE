/*
 * nede-term.h — [Terminal] section of nede.conf and the colour schemes,
 * shared by nedeterminal and NeDE Settings. Header-only, GLib only.
 */

#ifndef NEDE_TERM_H
#define NEDE_TERM_H

#include "nede-common.h"

typedef struct {
    const char *id;
    const char *label;            /* N_() */
    const char *fg, *bg, *cursor;
    const char *palette[16];      /* black..white, then the bright variants */
} NedeTermScheme;

static const NedeTermScheme NEDE_TERM_SCHEMES[] = {
    { "nede-dark", N_("NeDE Dark"), "#cdd6f4", "#1e1e2e", "#f5e0dc",
      { "#45475a", "#f38ba8", "#a6e3a1", "#f9e2af", "#89b4fa", "#f5c2e7", "#94e2d5", "#bac2de",
        "#585b70", "#f38ba8", "#a6e3a1", "#f9e2af", "#89b4fa", "#f5c2e7", "#94e2d5", "#a6adc8" } },
    { "nede-light", N_("NeDE Light"), "#4c4f69", "#eff1f5", "#dc8a78",
      { "#5c5f77", "#d20f39", "#40a02b", "#df8e1d", "#1e66f5", "#ea76cb", "#179299", "#acb0be",
        "#6c6f85", "#d20f39", "#40a02b", "#df8e1d", "#1e66f5", "#ea76cb", "#179299", "#bcc0cc" } },
    { "solarized-dark", N_("Solarized Dark"), "#839496", "#002b36", "#93a1a1",
      { "#073642", "#dc322f", "#859900", "#b58900", "#268bd2", "#d33682", "#2aa198", "#eee8d5",
        "#002b36", "#cb4b16", "#586e75", "#657b83", "#839496", "#6c71c4", "#93a1a1", "#fdf6e3" } },
    { "gruvbox-dark", N_("Gruvbox Dark"), "#ebdbb2", "#282828", "#ebdbb2",
      { "#282828", "#cc241d", "#98971a", "#d79921", "#458588", "#b16286", "#689d6a", "#a89984",
        "#928374", "#fb4934", "#b8bb26", "#fabd2f", "#83a598", "#d3869b", "#8ec07c", "#ebdbb2" } },
    { "classic", N_("Classic (black on white)"), "#000000", "#ffffff", "#000000",
      { "#000000", "#aa0000", "#00aa00", "#aa5500", "#0000aa", "#aa00aa", "#00aaaa", "#aaaaaa",
        "#555555", "#ff5555", "#55ff55", "#ffff55", "#5555ff", "#ff55ff", "#55ffff", "#ffffff" } },
    { NULL, NULL, NULL, NULL, NULL, { NULL } }
};

static inline const NedeTermScheme *nede_term_scheme(const char *id) {
    for (const NedeTermScheme *s = NEDE_TERM_SCHEMES; s->id; s++)
        if (g_strcmp0(s->id, id) == 0) return s;
    return &NEDE_TERM_SCHEMES[0];
}

typedef struct {
    char    *font;            /* Pango description, e.g. "Monospace 11" */
    char    *scheme;          /* id from NEDE_TERM_SCHEMES              */
    int      scrollback;      /* lines, 0..100000                       */
    char    *cursor_shape;    /* "block" | "ibeam" | "underline"        */
    gboolean cursor_blink;
    int      opacity;         /* background opacity %, 30..100          */
    char    *shell;           /* "" = $SHELL                            */
    gboolean confirm_close;   /* ask before closing a window with tabs  */
} NedeTermConfig;

static inline void nede_term_config_defaults(NedeTermConfig *c) {
    c->font = g_strdup("Monospace 11");
    c->scheme = g_strdup("nede-dark");
    c->scrollback = 10000;
    c->cursor_shape = g_strdup("block");
    c->cursor_blink = TRUE;
    c->opacity = 100;
    c->shell = g_strdup("");
    c->confirm_close = TRUE;
}

static inline void nede_term_config_clear(NedeTermConfig *c) {
    g_free(c->font);         c->font = NULL;
    g_free(c->scheme);       c->scheme = NULL;
    g_free(c->cursor_shape); c->cursor_shape = NULL;
    g_free(c->shell);        c->shell = NULL;
}

/* Fills *c; previous strings are NOT freed (call _clear first if reused). */
static inline void nede_term_config_load(GKeyFile *kf, NedeTermConfig *c) {
    c->font = nede_cfg_str(kf, "Terminal", "font", "Monospace 11");
    if (!*c->font) { g_free(c->font); c->font = g_strdup("Monospace 11"); }
    c->scheme = nede_cfg_str(kf, "Terminal", "scheme", "nede-dark");
    if (g_strcmp0(nede_term_scheme(c->scheme)->id, c->scheme) != 0) {
        g_free(c->scheme);
        c->scheme = g_strdup("nede-dark");
    }
    c->scrollback = NEDE_CLAMP(nede_cfg_int(kf, "Terminal", "scrollback", 10000), 0, 100000);
    c->cursor_shape = nede_cfg_str(kf, "Terminal", "cursor_shape", "block");
    if (g_strcmp0(c->cursor_shape, "ibeam") && g_strcmp0(c->cursor_shape, "underline")) {
        g_free(c->cursor_shape);
        c->cursor_shape = g_strdup("block");
    }
    c->cursor_blink = nede_cfg_bool(kf, "Terminal", "cursor_blink", TRUE);
    c->opacity = NEDE_CLAMP(nede_cfg_int(kf, "Terminal", "opacity", 100), 30, 100);
    c->shell = nede_cfg_str(kf, "Terminal", "shell", "");
    c->confirm_close = nede_cfg_bool(kf, "Terminal", "confirm_close", TRUE);
}

static inline void nede_term_config_store(GKeyFile *kf, const NedeTermConfig *c) {
    g_key_file_set_string (kf, "Terminal", "font", c->font && *c->font ? c->font : "Monospace 11");
    g_key_file_set_string (kf, "Terminal", "scheme", nede_term_scheme(c->scheme)->id);
    g_key_file_set_integer(kf, "Terminal", "scrollback", NEDE_CLAMP(c->scrollback, 0, 100000));
    g_key_file_set_string (kf, "Terminal", "cursor_shape",
                           !g_strcmp0(c->cursor_shape, "ibeam") ? "ibeam" :
                           !g_strcmp0(c->cursor_shape, "underline") ? "underline" : "block");
    g_key_file_set_boolean(kf, "Terminal", "cursor_blink", c->cursor_blink);
    g_key_file_set_integer(kf, "Terminal", "opacity", NEDE_CLAMP(c->opacity, 30, 100));
    g_key_file_set_string (kf, "Terminal", "shell", c->shell ? c->shell : "");
    g_key_file_set_boolean(kf, "Terminal", "confirm_close", c->confirm_close);
}

#endif /* NEDE_TERM_H */
