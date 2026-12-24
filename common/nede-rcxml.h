/*
 * nede-rcxml.h — read / change the theme name (<theme><name>) in labwc's rc.xml.
 *
 * Plain libc only (no GLib) so it can be unit-tested on its own. Strings
 * returned are malloc()ed: release them with free() (g_free() is the same).
 *
 * What it handles:
 *   - <theme> missing           -> a <theme> block is added before the closing root tag
 *   - <theme/>                  -> replaced by a block
 *   - <name> in <theme>         -> replaced / removed
 *   - <name> inside <font ...>  -> never touched (those are font names)
 *   - <!-- commented out -->    -> never touched
 */
#ifndef NEDE_RCXML_H
#define NEDE_RCXML_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Theme names that can be written into XML as they are (and are sane dir names) */
static inline int nede_rcxml_name_ok(const char *name) {
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n > 120) return 0;
    for (const char *p = name; *p; p++)
        if ((unsigned char)*p < 0x20 || strchr("<>&\"'", *p)) return 0;
    return 1;
}

/* First occurrence of `needle` at or after `from`, outside <!-- comments -->. */
static inline const char *nede_rcxml_find(const char *from, const char *needle) {
    size_t n = strlen(needle);
    for (const char *p = from; *p; ) {
        if (!strncmp(p, "<!--", 4)) {
            const char *e = strstr(p + 4, "-->");
            if (!e) return NULL;
            p = e + 3;
            continue;
        }
        if (!strncmp(p, needle, n)) return p;
        p++;
    }
    return NULL;
}

/* The <theme>...</theme> block: *open = just after "<theme>", *close = at "</theme>". */
static inline int nede_rcxml_theme_block(const char *xml, const char **open, const char **close) {
    const char *t = nede_rcxml_find(xml, "<theme>");
    if (!t) return 0;
    const char *c = nede_rcxml_find(t + 7, "</theme>");
    if (!c) return 0;
    *open = t + 7;
    *close = c;
    return 1;
}

/* The direct child <name>...</name> of the block: *start at "<name>", *end after "</name>",
 * *text = start of the text. Skips comments and everything inside <font ...>...</font>. */
static inline int nede_rcxml_theme_name(const char *open, const char *close,
                                        const char **start, const char **end, const char **text) {
    for (const char *p = open; p < close; ) {
        if (!strncmp(p, "<!--", 4)) {
            const char *e = strstr(p + 4, "-->");
            if (!e || e >= close) return 0;
            p = e + 3;
            continue;
        }
        if (!strncmp(p, "<font", 5) && (p[5] == ' ' || p[5] == '>' || p[5] == '/' || p[5] == '\t' || p[5] == '\n')) {
            const char *gt = strchr(p, '>');
            if (!gt || gt >= close) return 0;
            if (gt[-1] == '/') { p = gt + 1; continue; }          /* <font ... /> */
            const char *e = strstr(gt, "</font>");
            if (!e || e >= close) return 0;
            p = e + 7;
            continue;
        }
        if (!strncmp(p, "<name>", 6)) {
            const char *e = strstr(p + 6, "</name>");
            if (!e || e >= close) return 0;
            *start = p;
            *text = p + 6;
            *end = e + 7;
            return 1;
        }
        p++;
    }
    return 0;
}

/* Current theme name, or NULL when none is set (labwc then uses its default theme). */
static inline char *nede_rcxml_theme_get(const char *xml) {
    const char *open, *close, *start, *end, *text;
    if (!xml || !nede_rcxml_theme_block(xml, &open, &close)) return NULL;
    if (!nede_rcxml_theme_name(open, close, &start, &end, &text)) return NULL;
    const char *tend = end - 7;                                   /* at "</name>" */
    while (text < tend && (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r')) text++;
    while (tend > text && (tend[-1] == ' ' || tend[-1] == '\t' || tend[-1] == '\n' || tend[-1] == '\r')) tend--;
    if (tend == text) return NULL;
    char *out = (char *)malloc((size_t)(tend - text) + 1);
    if (!out) return NULL;
    memcpy(out, text, (size_t)(tend - text));
    out[tend - text] = '\0';
    return out;
}

static inline char *nede_rcxml_copy(const char *s) {
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (out) memcpy(out, s, n + 1);
    return out;
}

/* Copy xml with [from, to) replaced by `ins`. */
static inline char *nede_rcxml_splice(const char *xml, const char *from, const char *to, const char *ins) {
    size_t head = (size_t)(from - xml), tail = strlen(to), mid = strlen(ins);
    char *out = (char *)malloc(head + mid + tail + 1);
    if (!out) return NULL;
    memcpy(out, xml, head);
    memcpy(out + head, ins, mid);
    memcpy(out + head + mid, to, tail + 1);
    return out;
}

/*
 * Returns the new rc.xml text with the theme name set to `name` (NULL or "" = use the default
 * theme, i.e. no <name>). Returns NULL when it cannot be done (bad name, no root element...).
 * The result equals the input when nothing needs to change.
 */
static inline char *nede_rcxml_theme_set(const char *xml, const char *name) {
    if (!xml) return NULL;
    int has_name = name && *name;
    if (has_name && !nede_rcxml_name_ok(name)) return NULL;

    char elem[160] = "";
    if (has_name) snprintf(elem, sizeof elem, "<name>%s</name>", name);

    const char *open, *close, *start, *end, *text;
    if (nede_rcxml_theme_block(xml, &open, &close)) {
        if (nede_rcxml_theme_name(open, close, &start, &end, &text)) {
            if (has_name) return nede_rcxml_splice(xml, start, end, elem);
            /* remove the element together with its indentation and line break */
            const char *rs = start;
            while (rs > xml && (rs[-1] == ' ' || rs[-1] == '\t')) rs--;
            if (rs > xml && rs[-1] == '\n') rs--;
            return nede_rcxml_splice(xml, rs, end, "");
        }
        if (!has_name) return nede_rcxml_copy(xml);
        char ins[200];
        snprintf(ins, sizeof ins, "\n    %s", elem);
        return nede_rcxml_splice(xml, open, open, ins);
    }

    if (!has_name) return nede_rcxml_copy(xml);

    /* <theme/> or <theme /> -> a block */
    const char *sc = nede_rcxml_find(xml, "<theme/>");
    size_t sclen = 8;
    if (!sc) { sc = nede_rcxml_find(xml, "<theme />"); sclen = 9; }
    char block[260];
    snprintf(block, sizeof block, "<theme>\n    %s\n  </theme>", elem);
    if (sc) {
        /* splice needs the tail to start after the tag: build by hand */
        size_t head = (size_t)(sc - xml), tail = strlen(sc + sclen), mid = strlen(block);
        char *out = (char *)malloc(head + mid + tail + 1);
        if (!out) return NULL;
        memcpy(out, xml, head);
        memcpy(out + head, block, mid);
        memcpy(out + head + mid, sc + sclen, tail + 1);
        return out;
    }

    /* no <theme> at all: add one before the closing root tag (the last "</" in the file) */
    const char *last = NULL;
    for (const char *p = xml; (p = strstr(p, "</")) != NULL; p += 2) last = p;
    if (!last) return NULL;
    char ins[330];
    snprintf(ins, sizeof ins, "%s  %s\n", (last > xml && last[-1] != '\n') ? "\n" : "", block);
    return nede_rcxml_splice(xml, last, last, ins);
}

#endif /* NEDE_RCXML_H */
