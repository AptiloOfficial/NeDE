/*
 * nede-json.h — a small strict JSON reader (GLib only), enough for the
 * GitHub releases API. No json-glib dependency.
 *
 *   NjNode *root = nj_parse(text, len);       // NULL on any syntax error
 *   const char *tag = nj_str(nj_get(root, "tag_name"));
 *   nj_free(root);
 *
 * Limits: nesting depth 24. Numbers are doubles. Strings are UTF-8.
 */

#ifndef NEDE_JSON_H
#define NEDE_JSON_H

#include <glib.h>
#include <string.h>

typedef enum { NJ_NULL, NJ_BOOL, NJ_NUM, NJ_STR, NJ_ARR, NJ_OBJ } NjType;

typedef struct NjNode {
    NjType type;
    char *key;              /* member name when this node is inside an object */
    char *str;              /* NJ_STR */
    double num;             /* NJ_NUM */
    gboolean b;             /* NJ_BOOL */
    GPtrArray *items;       /* NJ_ARR / NJ_OBJ: NjNode* */
} NjNode;

typedef struct { const char *p, *end; int depth; } NjP;

#define NJ_MAX_DEPTH 24

static inline void nj_free(NjNode *n) {
    if (!n) return;
    g_free(n->key);
    g_free(n->str);
    if (n->items) g_ptr_array_free(n->items, TRUE);   /* children freed via the array's destroy func */
    g_free(n);
}

static inline void nj_free_cb(gpointer n) { nj_free(n); }

static inline void nj_ws(NjP *s) {
    while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r')) s->p++;
}

static inline int nj_hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        int c = g_ascii_xdigit_value(p[i]);
        if (c < 0 || !g_ascii_isxdigit(p[i])) return -1;
        v = v * 16 + c;
    }
    return v;
}

/* Parses a string literal at s->p (which must be on the opening quote). */
static inline char *nj_string(NjP *s) {
    if (s->p >= s->end || *s->p != '"') return NULL;
    s->p++;
    GString *o = g_string_new(NULL);
    while (s->p < s->end) {
        unsigned char c = (unsigned char)*s->p++;
        if (c == '"') {
            if (!g_utf8_validate(o->str, (gssize)o->len, NULL)) break;
            return g_string_free(o, FALSE);
        }
        if (c < 0x20) break;                              /* raw control char */
        if (c != '\\') { g_string_append_c(o, (char)c); continue; }
        if (s->p >= s->end) break;
        char e = *s->p++;
        switch (e) {
        case '"': case '\\': case '/': g_string_append_c(o, e); break;
        case 'b': g_string_append_c(o, '\b'); break;
        case 'f': g_string_append_c(o, '\f'); break;
        case 'n': g_string_append_c(o, '\n'); break;
        case 'r': g_string_append_c(o, '\r'); break;
        case 't': g_string_append_c(o, '\t'); break;
        case 'u': {
            if (s->end - s->p < 4) goto fail;
            int cp = nj_hex4(s->p);
            if (cp < 0) goto fail;
            s->p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {           /* surrogate pair */
                if (s->end - s->p < 6 || s->p[0] != '\\' || s->p[1] != 'u') goto fail;
                int lo = nj_hex4(s->p + 2);
                if (lo < 0xDC00 || lo > 0xDFFF) goto fail;
                s->p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                goto fail;
            }
            if (cp == 0) goto fail;                       /* NUL would truncate C strings */
            g_string_append_unichar(o, (gunichar)cp);
            break;
        }
        default: goto fail;
        }
    }
fail:
    g_string_free(o, TRUE);
    return NULL;
}

static inline NjNode *nj_value(NjP *s);

static inline NjNode *nj_new(NjType t) {
    NjNode *n = g_new0(NjNode, 1);
    n->type = t;
    if (t == NJ_ARR || t == NJ_OBJ) n->items = g_ptr_array_new_with_free_func(nj_free_cb);
    return n;
}

static inline gboolean nj_lit(NjP *s, const char *w) {
    gsize l = strlen(w);
    if ((gsize)(s->end - s->p) < l || strncmp(s->p, w, l) != 0) return FALSE;
    s->p += l;
    return TRUE;
}

static inline NjNode *nj_value(NjP *s) {
    nj_ws(s);
    if (s->p >= s->end) return NULL;
    if (s->depth >= NJ_MAX_DEPTH) return NULL;
    char c = *s->p;

    if (c == '{' || c == '[') {
        gboolean obj = (c == '{');
        char close = obj ? '}' : ']';
        NjNode *n = nj_new(obj ? NJ_OBJ : NJ_ARR);
        s->p++;
        s->depth++;
        nj_ws(s);
        if (s->p < s->end && *s->p == close) { s->p++; s->depth--; return n; }
        for (;;) {
            char *key = NULL;
            nj_ws(s);
            if (obj) {
                key = nj_string(s);
                if (!key) { nj_free(n); return NULL; }
                nj_ws(s);
                if (s->p >= s->end || *s->p != ':') { g_free(key); nj_free(n); return NULL; }
                s->p++;
            }
            NjNode *v = nj_value(s);
            if (!v) { g_free(key); nj_free(n); return NULL; }
            v->key = key;
            g_ptr_array_add(n->items, v);
            nj_ws(s);
            if (s->p >= s->end) { nj_free(n); return NULL; }
            if (*s->p == ',') { s->p++; continue; }
            if (*s->p == close) { s->p++; break; }
            nj_free(n);
            return NULL;
        }
        s->depth--;
        return n;
    }
    if (c == '"') {
        char *str = nj_string(s);
        if (!str) return NULL;
        NjNode *n = nj_new(NJ_STR);
        n->str = str;
        return n;
    }
    if (c == 't' || c == 'f') {
        gboolean t = (c == 't');
        if (!nj_lit(s, t ? "true" : "false")) return NULL;
        NjNode *n = nj_new(NJ_BOOL);
        n->b = t;
        return n;
    }
    if (c == 'n') {
        if (!nj_lit(s, "null")) return NULL;
        return nj_new(NJ_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *q = s->p;
        if (*q == '-') q++;
        if (q >= s->end || *q < '0' || *q > '9') return NULL;
        while (q < s->end && ((*q >= '0' && *q <= '9') || *q == '.' || *q == 'e' ||
                              *q == 'E' || *q == '+' || *q == '-')) q++;
        char *tok = g_strndup(s->p, (gsize)(q - s->p));
        char *endp = NULL;
        double d = g_ascii_strtod(tok, &endp);
        gboolean ok = endp && *endp == '\0';
        g_free(tok);
        if (!ok) return NULL;
        s->p = q;
        NjNode *n = nj_new(NJ_NUM);
        n->num = d;
        return n;
    }
    return NULL;
}

/* Whole-document parse: trailing garbage is an error. */
static inline NjNode *nj_parse(const char *text, gsize len) {
    if (!text) return NULL;
    NjP s = { text, text + len, 0 };
    NjNode *n = nj_value(&s);
    if (!n) return NULL;
    nj_ws(&s);
    if (s.p != s.end) { nj_free(n); return NULL; }
    return n;
}

/* Member of an object, or NULL. */
static inline NjNode *nj_get(const NjNode *o, const char *key) {
    if (!o || o->type != NJ_OBJ) return NULL;
    for (guint i = 0; i < o->items->len; i++) {
        NjNode *c = g_ptr_array_index(o->items, i);
        if (c->key && strcmp(c->key, key) == 0) return c;
    }
    return NULL;
}

static inline const char *nj_str(const NjNode *n) {
    return (n && n->type == NJ_STR) ? n->str : NULL;
}

static inline gboolean nj_true(const NjNode *n) {
    return n && n->type == NJ_BOOL && n->b;
}

#endif /* NEDE_JSON_H */
