/*
 * nede-update.h — GitHub release lookup for NeDE Settings (GLib only, no
 * network code here: the caller fetches the JSON with curl). Everything that
 * decides what we may download lives in this file so it can be tested.
 *
 * Rules:
 *   - only https://github.com/<repo>/ and https://api.github.com/repos/<repo>/
 *   - tag and file names are restricted to [A-Za-z0-9._-]
 *   - drafts and pre-releases are ignored
 *   - preferred archive: an uploaded .tar.gz/.tgz (then .zip) with "nede" in
 *     its name; otherwise the source tarball of the tag
 *   - SHA-256 is verified when the release publishes it (assets[].digest)
 */

#ifndef NEDE_UPDATE_H
#define NEDE_UPDATE_H

#include <glib.h>
#include <string.h>
#include <stdio.h>
#include "nede-json.h"

#define NEDE_REPO         "AptiloOfficial/NeDE"
#define NEDE_API_LATEST   "https://api.github.com/repos/" NEDE_REPO "/releases/latest"
#define NEDE_URL_PREFIX_1 "https://github.com/" NEDE_REPO "/"
#define NEDE_URL_PREFIX_2 "https://api.github.com/repos/" NEDE_REPO "/"

typedef struct {
    char *tag;          /* "v0.2.0"                                        */
    char *version;      /* "0.2.0"                                         */
    char *notes;        /* release description (Markdown, shown as text)   */
    char *page_url;     /* html_url                                        */
    char *dl_url;       /* archive to download                             */
    char *dl_name;      /* file name to store it under                     */
    char *sha256;       /* lower-case hex, or NULL if not published        */
    gboolean is_zip;
    gboolean is_source; /* source tarball of the tag (no uploaded archive) */
} NedeRelease;

static inline void nede_release_clear(NedeRelease *r) {
    g_free(r->tag); g_free(r->version); g_free(r->notes); g_free(r->page_url);
    g_free(r->dl_url); g_free(r->dl_name); g_free(r->sha256);
    memset(r, 0, sizeof *r);
}

/* ---- version numbers ------------------------------------------------ */

/* "v0.2.1", "0.2", "0.3.0-rc1" -> v[3]; *pre is TRUE if there is a suffix. */
static inline gboolean nede_version_parse(const char *s, int v[3], gboolean *pre) {
    v[0] = v[1] = v[2] = 0;
    *pre = FALSE;
    if (!s) return FALSE;
    if (*s == 'v' || *s == 'V') s++;
    if (!g_ascii_isdigit(*s)) return FALSE;
    for (int i = 0; i < 3; i++) {
        if (!g_ascii_isdigit(*s)) return FALSE;
        long n = 0;
        while (g_ascii_isdigit(*s)) { n = n * 10 + (*s - '0'); if (n > 100000) return FALSE; s++; }
        v[i] = (int)n;
        if (*s == '.' && i < 2) { s++; continue; }
        break;
    }
    if (*s) *pre = TRUE;
    return TRUE;
}

/* <0 if a is older than b, 0 if equal, >0 if newer. Unparsable -> 0. */
static inline int nede_version_cmp(const char *a, const char *b) {
    int va[3], vb[3];
    gboolean pa, pb;
    if (!nede_version_parse(a, va, &pa) || !nede_version_parse(b, vb, &pb)) return 0;
    for (int i = 0; i < 3; i++)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    if (pa != pb) return pa ? -1 : 1;                 /* 0.2.0-rc1 < 0.2.0 */
    return 0;
}

/* ---- what we are willing to download -------------------------------- */

static inline gboolean nede_safe_name(const char *s, gsize maxlen) {
    if (!s || !*s || strlen(s) > maxlen) return FALSE;
    if (s[0] == '.' || s[0] == '-') return FALSE;
    for (const char *p = s; *p; p++)
        if (!(g_ascii_isalnum(*p) || *p == '.' || *p == '_' || *p == '-')) return FALSE;
    return strstr(s, "..") == NULL;
}

static inline gboolean nede_url_allowed(const char *url) {
    if (!url) return FALSE;
    if (!g_str_has_prefix(url, NEDE_URL_PREFIX_1) && !g_str_has_prefix(url, NEDE_URL_PREFIX_2))
        return FALSE;
    if (strlen(url) > 512 || strstr(url, "/../")) return FALSE;
    for (const char *p = url; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c >= 0x7f || strchr("\"'`<>\\|^{}", c)) return FALSE;
    }
    return TRUE;
}

static inline gboolean nede_hex64(const char *s) {
    if (!s || strlen(s) != 64) return FALSE;
    for (; *s; s++) if (!g_ascii_isxdigit(*s)) return FALSE;
    return TRUE;
}

static inline gboolean nede_name_has_suffix_ci(const char *name, const char *suffix) {
    char *l = g_ascii_strdown(name, -1);
    gboolean r = g_str_has_suffix(l, suffix);
    g_free(l);
    return r;
}

/* ---- parsing the API response --------------------------------------- */

/* Fills *out. Returns FALSE and sets *err (g_malloc'd, English, for logs)
 * when the response is unusable. have_unzip: a .zip asset is acceptable. */
static inline gboolean nede_release_parse(const char *json, gsize len, gboolean have_unzip,
                                          NedeRelease *out, char **err) {
    memset(out, 0, sizeof *out);
    NjNode *root = nj_parse(json, len);
    if (!root || root->type != NJ_OBJ) {
        nj_free(root);
        *err = g_strdup("not a JSON object");
        return FALSE;
    }

    const char *tag = nj_str(nj_get(root, "tag_name"));
    if (!tag || !nede_safe_name(tag, 40)) {
        nj_free(root);
        *err = g_strdup("missing or unsafe tag_name");
        return FALSE;
    }
    if (nj_true(nj_get(root, "draft")) || nj_true(nj_get(root, "prerelease"))) {
        nj_free(root);
        *err = g_strdup("latest release is a draft or pre-release");
        return FALSE;
    }
    int vv[3]; gboolean pre;
    if (!nede_version_parse(tag, vv, &pre)) {
        nj_free(root);
        *err = g_strdup("tag is not a version number");
        return FALSE;
    }

    out->tag = g_strdup(tag);
    out->version = g_strdup(*tag == 'v' || *tag == 'V' ? tag + 1 : tag);

    const char *body = nj_str(nj_get(root, "body"));
    if (body) {
        out->notes = g_strndup(body, 6000);
        if (!g_utf8_validate(out->notes, -1, NULL)) {      /* cut in the middle of a character */
            char *end = (char *)g_utf8_find_prev_char(out->notes, out->notes + strlen(out->notes));
            if (end) *end = '\0';
        }
    }
    const char *page = nj_str(nj_get(root, "html_url"));
    if (page && nede_url_allowed(page)) out->page_url = g_strdup(page);

    /* best uploaded archive */
    int best = 0;
    NjNode *assets = nj_get(root, "assets");
    if (assets && assets->type == NJ_ARR) {
        for (guint i = 0; i < assets->items->len; i++) {
            NjNode *a = g_ptr_array_index(assets->items, i);
            const char *name = nj_str(nj_get(a, "name"));
            const char *url  = nj_str(nj_get(a, "browser_download_url"));
            if (!name || !url || !nede_safe_name(name, 100) || !nede_url_allowed(url)) continue;
            char *low = g_ascii_strdown(name, -1);
            gboolean ours = strstr(low, "nede") != NULL;
            g_free(low);
            if (!ours) continue;
            int score = 0;
            gboolean zip = FALSE;
            if (nede_name_has_suffix_ci(name, ".tar.gz") || nede_name_has_suffix_ci(name, ".tgz")) score = 2;
            else if (have_unzip && nede_name_has_suffix_ci(name, ".zip")) { score = 1; zip = TRUE; }
            if (score <= best) continue;
            best = score;
            g_free(out->dl_url); g_free(out->dl_name); g_free(out->sha256);
            out->dl_url = g_strdup(url);
            out->dl_name = g_strdup(name);
            out->is_zip = zip;
            out->sha256 = NULL;
            const char *dg = nj_str(nj_get(a, "digest"));          /* "sha256:<hex>" */
            if (dg && g_str_has_prefix(dg, "sha256:") && nede_hex64(dg + 7))
                out->sha256 = g_ascii_strdown(dg + 7, -1);
        }
    }

    /* fallback: source tarball of the tag (always exists for a release) */
    if (!out->dl_url) {
        const char *tb = nj_str(nj_get(root, "tarball_url"));
        if (!tb || !nede_url_allowed(tb)) {
            nj_free(root);
            nede_release_clear(out);
            *err = g_strdup("no downloadable archive");
            return FALSE;
        }
        out->dl_url = g_strdup(tb);
        out->dl_name = g_strdup_printf("NeDE-%s.tar.gz", out->tag);
        out->is_source = TRUE;
    }

    nj_free(root);
    return TRUE;
}

/* ---- checksum ------------------------------------------------------- */

/* Lower-case hex SHA-256 of a file, or NULL on read error. */
static inline char *nede_sha256_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    GChecksum *c = g_checksum_new(G_CHECKSUM_SHA256);
    guchar buf[65536];
    size_t n;
    gboolean ok = TRUE;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) g_checksum_update(c, buf, (gssize)n);
    if (ferror(f)) ok = FALSE;
    fclose(f);
    char *hex = ok ? g_strdup(g_checksum_get_string(c)) : NULL;
    g_checksum_free(c);
    return hex;
}

#endif /* NEDE_UPDATE_H */
