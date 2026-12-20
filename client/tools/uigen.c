/* uigen.c — the client UI model generator.
 *
 * client/ui/model.json is the source of truth for the interface's page
 * inventory, shared behaviour facts and Salt wireframes. This host tool
 * validates the model against the client sources and the message catalogs,
 * then writes docs/design/ui puml files and updates the marked blocks in
 * docs/design/ui/README.md. client/check.sh regenerates into a scratch
 * directory and fails on any difference ("generated files are never edited
 * by hand", as with core/gen).
 *
 * Plain C23, no external dependencies beyond the core's JSON substrate.
 */
#include "hc_arena.h"
#include "hc_buf.h"
#include "hc_json.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UI_FILE_MAX (4u * 1024u * 1024u)
#define UI_MAX_PAGES 64u
#define UI_MAX_DEST 8u
#define UI_PROSE_WIDTH 72u
#define UI_MAX_TOKENS 256u
#define UI_TOKEN_MAX 96u

static bool fail(char *err, size_t cap, const char *fmt, ...)
{
    va_list ap;
    if(err != NULL && cap > 0) {
        va_start(ap, fmt);
        (void)vsnprintf(err, cap, fmt, ap);
        va_end(ap);
    }
    return false;
}

static char *read_file(const char *path, size_t *len_out, char *err,
    size_t errsz)
{
    FILE *f = fopen(path, "rb");
    if(f == NULL) {
        (void)fail(err, errsz, "cannot open %s", path);
        return NULL;
    }
    size_t cap = 64u * 1024u, len = 0;
    char *buf = malloc(cap);
    if(buf == NULL) {
        (void)fclose(f);
        (void)fail(err, errsz, "out of memory reading %s", path);
        return NULL;
    }
    for(;;) {
        if(len == cap) {
            if(cap >= UI_FILE_MAX) {
                free(buf);
                (void)fclose(f);
                (void)fail(err, errsz, "%s exceeds %u bytes", path,
                    (unsigned)UI_FILE_MAX);
                return NULL;
            }
            cap *= 2u;
            if(cap > UI_FILE_MAX) cap = UI_FILE_MAX;
            char *grown = realloc(buf, cap);
            if(grown == NULL) {
                free(buf);
                (void)fclose(f);
                (void)fail(err, errsz, "out of memory reading %s", path);
                return NULL;
            }
            buf = grown;
        }
        size_t got = fread(buf + len, 1u, cap - len, f);
        len += got;
        if(got == 0) break;
    }
    if(ferror(f)) {
        free(buf);
        (void)fclose(f);
        (void)fail(err, errsz, "cannot read %s", path);
        return NULL;
    }
    (void)fclose(f);
    if(len >= UI_FILE_MAX) {
        free(buf);
        (void)fail(err, errsz, "%s is too large", path);
        return NULL;
    }
    buf[len] = '\0';
    *len_out = len;
    return buf;
}

static bool put_file(const char *path, const char *data, size_t len,
    char *err, size_t errsz)
{
    FILE *f = fopen(path, "wb");
    if(f == NULL) return fail(err, errsz, "cannot write %s", path);
    bool ok = fwrite(data, 1u, len, f) == len;
    if(fclose(f) != 0) ok = false;
    if(!ok) return fail(err, errsz, "cannot write %s", path);
    return true;
}

static const hc_jnode *jget(const hc_jnode *obj, const char *key)
{
    return obj != NULL ? hc_jobj_get(obj, key) : NULL;
}

static const char *jstr(const hc_jnode *obj, const char *key)
{
    const hc_jnode *n = jget(obj, key);
    return n != NULL && n->type == HC_J_STR ? n->str : NULL;
}

static const char *req_str(const hc_jnode *obj, const char *key,
    const char *ctx, char *err, size_t errsz)
{
    const char *s = jstr(obj, key);
    if(s == NULL) (void)fail(err, errsz, "%s: missing string '%s'", ctx, key);
    return s;
}

static bool catalog_has(const hc_jnode *cat, const char *key)
{
    return jget(cat, key) != NULL;
}

static const char *catalog_text(const hc_jnode *cat, const char *key)
{
    const hc_jnode *n = jget(cat, key);
    if(n == NULL) return NULL;
    if(n->type == HC_J_STR) return n->str;
    if(n->type == HC_J_OBJ) {
        const char *other = jstr(n, "other");
        return other;
    }
    return NULL;
}

/* Collect identifiers with a given prefix from a header file. */
static bool collect_prefix(const char *path, const char *prefix,
    const char *exclude, char out[UI_MAX_PAGES][96], size_t *n_out,
    char *err, size_t errsz)
{
    size_t len = 0, n = 0;
    char *text = read_file(path, &len, err, errsz);
    if(text == NULL) return false;
    const size_t plen = strlen(prefix);
    for(size_t i = 0; i < len; i++) {
        if(i + plen > len) break;
        if(i > 0 && ((text[i - 1] >= 'A' && text[i - 1] <= 'Z')
            || (text[i - 1] >= 'a' && text[i - 1] <= 'z')
            || (text[i - 1] >= '0' && text[i - 1] <= '9')
            || text[i - 1] == '_')) continue;
        if(strncmp(text + i, prefix, plen) != 0) continue;
        size_t j = i + plen;
        while(j < len && ((text[j] >= 'A' && text[j] <= 'Z')
            || (text[j] >= '0' && text[j] <= '9') || text[j] == '_')) j++;
        if(j == i + plen) continue;
        size_t idlen = j - i;
        if(idlen >= 96u) {
            free(text);
            return fail(err, errsz, "%s: identifier too long", path);
        }
        char id[96];
        memcpy(id, text + i, idlen);
        id[idlen] = '\0';
        if(exclude != NULL && strcmp(id, exclude) == 0) {
            i = j - 1u;
            continue;
        }
        bool seen = false;
        for(size_t k = 0; k < n; k++) {
            if(strcmp(out[k], id) == 0) seen = true;
        }
        if(!seen) {
            if(n >= UI_MAX_PAGES) {
                free(text);
                return fail(err, errsz, "%s: too many %s identifiers", path,
                    prefix);
            }
            (void)snprintf(out[n], sizeof(out[n]), "%s", id);
            n++;
        }
        i = j - 1u;
    }
    free(text);
    *n_out = n;
    return true;
}

static char *builder_body(const char *ui_dir, const char *source,
    const char *builder, char *err, size_t errsz)
{
    char path[1024];
    (void)snprintf(path, sizeof(path), "%s/%s", ui_dir, source);
    size_t len = 0;
    char *text = read_file(path, &len, err, errsz);
    if(text == NULL) return NULL;
    char needle[256];
    (void)snprintf(needle, sizeof(needle), "static void %s(void)", builder);
    char *pos = strstr(text, needle);
    if(pos == NULL) {
        free(text);
        (void)fail(err, errsz, "%s: builder '%s' not found in %s", source,
            builder, path);
        return NULL;
    }
    char *brace = strchr(pos + strlen(needle), '{');
    if(brace == NULL) {
        free(text);
        (void)fail(err, errsz, "%s: builder '%s' has no body", source,
            builder);
        return NULL;
    }
    size_t start = (size_t)(brace - text);
    int depth = 0;
    int state = 0; /* 0 code, 1 line comment, 2 block comment, 3 string, 4 char */
    size_t end = len;
    bool closed = false;
    for(size_t i = start; i < len; i++) {
        const char c = text[i];
        const char n = i + 1u < len ? text[i + 1u] : '\0';
        if(state == 0) {
            if(c == '/' && n == '/') { state = 1; i++; continue; }
            if(c == '/' && n == '*') { state = 2; i++; continue; }
            if(c == '"') { state = 3; continue; }
            if(c == '\'') { state = 4; continue; }
            if(c == '{') depth++;
            else if(c == '}') {
                depth--;
                if(depth == 0) { end = i; closed = true; break; }
            }
        }
        else if(state == 1) {
            if(c == '\n') state = 0;
        }
        else if(state == 2) {
            if(c == '*' && n == '/') { state = 0; i++; }
        }
        else if(state == 3) {
            if(c == '\\') i++;
            else if(c == '"') state = 0;
        }
        else if(state == 4) {
            if(c == '\\') i++;
            else if(c == '\'') state = 0;
        }
    }
    if(!closed) {
        free(text);
        (void)fail(err, errsz, "%s: builder '%s' body does not close", source,
            builder);
        return NULL;
    }
    size_t blen = end - (start + 1u);
    char *body = malloc(blen + 1u);
    if(body == NULL) {
        free(text);
        (void)fail(err, errsz, "out of memory");
        return NULL;
    }
    memcpy(body, text + start + 1u, blen);
    body[blen] = '\0';
    free(text);
    return body;
}

static bool add_token(char out[UI_MAX_TOKENS][UI_TOKEN_MAX], size_t *n,
    const char *s, size_t len, char *err, size_t errsz)
{
    if(len == 0 || len >= UI_TOKEN_MAX) {
        return fail(err, errsz, "token too long: %.80s", s);
    }
    char tok[UI_TOKEN_MAX];
    memcpy(tok, s, len);
    tok[len] = '\0';
    for(size_t i = 0; i < *n; i++) {
        if(strcmp(out[i], tok) == 0) return true;
    }
    if(*n >= UI_MAX_TOKENS) {
        return fail(err, errsz, "too many tokens in a page builder");
    }
    memcpy(out[*n], tok, len + 1u);
    (*n)++;
    return true;
}

/* Collect T("key") catalog literals and *_cb callback identifiers from a
 * builder body, skipping comments and string/char literals except the
 * string literal of a T(...) call. */
static bool builder_tokens(const char *body,
    char keys[UI_MAX_TOKENS][UI_TOKEN_MAX], size_t *n_keys,
    char acts[UI_MAX_TOKENS][UI_TOKEN_MAX], size_t *n_acts,
    char *err, size_t errsz)
{
    const size_t len = strlen(body);
    *n_keys = 0;
    *n_acts = 0;
    for(size_t i = 0; i < len; ) {
        const char c = body[i];
        const char n = i + 1u < len ? body[i + 1u] : '\0';
        if(c == '/' && n == '/') {
            i += 2u;
            while(i < len && body[i] != '\n') i++;
            continue;
        }
        if(c == '/' && n == '*') {
            i += 2u;
            while(i + 1u < len && !(body[i] == '*' && body[i + 1u] == '/')) i++;
            if(i + 1u < len) i += 2u;
            continue;
        }
        if(c == '"' || c == '\'') {
            const char q = c;
            i++;
            while(i < len && body[i] != q) {
                if(body[i] == '\\' && i + 1u < len) i++;
                i++;
            }
            if(i < len) i++;
            continue;
        }
        if(c == 'T' && i + 1u < len && body[i + 1u] == '(') {
            size_t j = i + 2u;
            while(j < len && (body[j] == ' ' || body[j] == '\t'
                || body[j] == '\n')) j++;
            if(j < len && body[j] == '"') {
                j++;
                size_t k = j;
                while(k < len && body[k] != '"') k++;
                if(k < len) {
                    if(!add_token(keys, n_keys, body + j, k - j, err, errsz)) {
                        return false;
                    }
                    i = k + 1u;
                    continue;
                }
            }
        }
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
            size_t j = i + 1u;
            while(j < len && ((body[j] >= 'A' && body[j] <= 'Z')
                || (body[j] >= 'a' && body[j] <= 'z')
                || (body[j] >= '0' && body[j] <= '9') || body[j] == '_')) j++;
            static const char LVGL_ADD[] = "lv_obj_add_event_cb";
            const size_t lvlen = sizeof(LVGL_ADD) - 1u;
            if(j - i >= 3u && strncmp(body + j - 3u, "_cb", 3u) == 0
                && !(j - i == lvlen
                    && strncmp(body + i, LVGL_ADD, lvlen) == 0)) {
                if(!add_token(acts, n_acts, body + i, j - i, err, errsz)) {
                    return false;
                }
            }
            i = j;
            continue;
        }
        i++;
    }
    return true;
}

static bool token_in(const char arr[UI_MAX_TOKENS][UI_TOKEN_MAX], size_t n,
    const char *tok)
{
    for(size_t i = 0; i < n; i++) {
        if(strcmp(arr[i], tok) == 0) return true;
    }
    return false;
}

static bool compare_token_set(const hc_jnode *model_arr,
    const char arr[UI_MAX_TOKENS][UI_TOKEN_MAX], size_t n,
    const char *page_id, const char *what, const hc_jnode *en,
    const hc_jnode *ru, bool keys_are_catalogs, char *err, size_t errsz)
{
    if(model_arr == NULL || model_arr->type != HC_J_ARR) {
        return fail(err, errsz, "page %s needs a %s array", page_id, what);
    }
    size_t seen = 0;
    for(const hc_jnode *it = model_arr->child; it != NULL; it = it->next) {
        if(it->type != HC_J_STR) {
            return fail(err, errsz, "page %s %s entries must be strings",
                page_id, what);
        }
        if(keys_are_catalogs && (!catalog_has(en, it->str)
            || !catalog_has(ru, it->str))) {
            return fail(err, errsz, "page %s %s key '%s' missing from catalogs",
                page_id, what, it->str);
        }
        if(!token_in(arr, n, it->str)) {
            return fail(err, errsz,
                "page %s (%s) declares %s '%s' but the builder no longer has it",
                page_id, what, what, it->str);
        }
        seen++;
    }
    for(size_t i = 0; i < n; i++) {
        bool listed = false;
        for(const hc_jnode *it = model_arr->child; it != NULL; it = it->next) {
            if(it->type == HC_J_STR && strcmp(it->str, arr[i]) == 0) listed = true;
        }
        if(!listed) {
            return fail(err, errsz,
                "page %s builder has unmodelled %s '%s'", page_id, what,
                arr[i]);
        }
    }
    (void)seen;
    return true;
}

/* Check a quoted string against the catalog-key shape. */
static bool key_like(const char *s)
{
    if(s[0] < 'a' || s[0] > 'z') return false;
    bool dot = false;
    bool segment = true;
    for(size_t i = 0; s[i] != '\0'; i++) {
        const char c = s[i];
        if(c == '.') {
            if(!segment) return false;
            dot = true;
            segment = false;
            continue;
        }
        if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '_' || c == '-') {
            segment = true;
            continue;
        }
        return false;
    }
    if(!dot || !segment) return false;
    const size_t n = strlen(s);
    if((n >= 2u && strcmp(s + n - 2u, ".h") == 0)
        || (n >= 4u && strcmp(s + n - 4u, ".hcb") == 0)
        || (n >= 2u && strcmp(s + n - 2u, ".c") == 0)) {
        return false;
    }
    return true;
}

static bool scan_c_strings(const char *path, const hc_jnode *en,
    const hc_jnode *ru, char *err, size_t errsz)
{
    size_t len = 0;
    char *text = read_file(path, &len, err, errsz);
    if(text == NULL) return false;
    char lit[160];
    size_t i = 0;
    bool ok = true;
    while(i < len && ok) {
        const char c = text[i];
        if(c == '/' && i + 1u < len && text[i + 1u] == '/') {
            i += 2u;
            while(i < len && text[i] != '\n') i++;
            continue;
        }
        if(c == '/' && i + 1u < len && text[i + 1u] == '*') {
            i += 2u;
            while(i + 1u < len && !(text[i] == '*' && text[i + 1u] == '/')) i++;
            if(i + 1u < len) i += 2u;
            continue;
        }
        if(c == '"') {
            size_t n = 0;
            i++;
            while(i < len && text[i] != '"' && text[i] != '\n') {
                if(text[i] == '\\' && i + 1u < len) i++;
                if(n + 1u < sizeof(lit)) lit[n++] = text[i];
                i++;
            }
            if(i < len && text[i] == '"') i++;
            lit[n] = '\0';
            /* Skip the two quoted header names in #include lines. */
            size_t line_start = i;
            while(line_start > 0 && text[line_start - 1u] != '\n')
                line_start--;
            bool include = false;
            size_t k = line_start;
            while(k < i && (text[k] == ' ' || text[k] == '\t')) k++;
            if(k + 8u < i && strncmp(text + k, "#include", 8) == 0)
                include = true;
            if(!include && key_like(lit)) {
                if(!catalog_has(en, lit) || !catalog_has(ru, lit)) {
                    ok = fail(err, errsz, "%s uses unknown catalog key '%s'",
                        path, lit);
                }
            }
            continue;
        }
        i++;
    }
    free(text);
    return ok;
}

static bool scan_ui_catalogs(const char *ui_dir, const hc_jnode *en,
    const hc_jnode *ru, char *err, size_t errsz)
{
    DIR *d = opendir(ui_dir);
    if(d == NULL) return fail(err, errsz, "cannot open %s", ui_dir);
    bool ok = true;
    struct dirent *e;
    while(ok && (e = readdir(d)) != NULL) {
        const size_t n = strlen(e->d_name);
        if(n < 3u || strcmp(e->d_name + n - 2u, ".c") != 0) continue;
        const bool is_screens = strcmp(e->d_name, "screens.c") == 0;
        const bool is_ui = strncmp(e->d_name, "ui_", 3u) == 0;
        if(!is_screens && !is_ui) continue;
        char path[1200];
        (void)snprintf(path, sizeof(path), "%s/%s", ui_dir, e->d_name);
        ok = scan_c_strings(path, en, ru, err, errsz);
    }
    (void)closedir(d);
    return ok;
}

static bool catalogs_same(const hc_jnode *en, const hc_jnode *ru,
    char *err, size_t errsz)
{
    if(en == NULL || ru == NULL || en->type != HC_J_OBJ
        || ru->type != HC_J_OBJ) {
        return fail(err, errsz, "catalogs are not JSON objects");
    }
    /* hc_json rejects duplicate keys; compare every key both ways. */
    for(const hc_jnode *k = en->child; k != NULL; k = k->next) {
        if(k->key == NULL || !catalog_has(ru, k->key)) {
            return fail(err, errsz, "ru.json lacks key '%s'",
                k->key != NULL ? k->key : "?");
        }
    }
    for(const hc_jnode *k = ru->child; k != NULL; k = k->next) {
        if(k->key == NULL || !catalog_has(en, k->key)) {
            return fail(err, errsz, "en.json lacks key '%s'",
                k->key != NULL ? k->key : "?");
        }
    }
    return true;
}

/* ─────────────────────────── model validation ─────────────────────────── */

static bool find_page(const hc_jnode *pages, const char *id)
{
    for(const hc_jnode *p = pages->child; p != NULL; p = p->next) {
        const char *pid = jstr(p, "id");
        if(pid != NULL && strcmp(pid, id) == 0) return true;
    }
    return false;
}

static bool validate_pages(const hc_jnode *model, const hc_jnode *en,
    const hc_jnode *ru, const char *ui_dir, const char *ui_header,
    char *err, size_t errsz)
{
    const hc_jnode *pages = jget(model, "pages");
    const hc_jnode *dests = jget(model, "destinations");
    if(pages == NULL || pages->type != HC_J_ARR || dests == NULL
        || dests->type != HC_J_ARR) {
        return fail(err, errsz, "model needs pages and destinations arrays");
    }
    char page_ids[UI_MAX_PAGES][96];
    char page_tabs[UI_MAX_PAGES][32];
    char page_kind[UI_MAX_PAGES][16];
    bool page_listed[UI_MAX_PAGES];
    size_t np = 0;
    const hc_jnode *p;
    for(p = pages->child; p != NULL; p = p->next) {
        if(np >= UI_MAX_PAGES) return fail(err, errsz, "too many model pages");
        const char *id = req_str(p, "id", "page", err, errsz);
        if(id == NULL) return false;
        (void)snprintf(page_ids[np], sizeof(page_ids[0]), "%s", id);
        const char *enm = req_str(p, "enum", id, err, errsz);
        if(enm == NULL) return false;
        const char *tab = req_str(p, "tab", id, err, errsz);
        if(tab == NULL) return false;
        const char *kind = req_str(p, "kind", id, err, errsz);
        if(kind == NULL) return false;
        if(strcmp(kind, "root") != 0 && strcmp(kind, "detail") != 0) {
            return fail(err, errsz, "page %s has bad kind '%s'", id, kind);
        }
        if(strlen(tab) >= sizeof(page_tabs[0])) {
            return fail(err, errsz, "page %s tab id too long", id);
        }
        (void)snprintf(page_tabs[np], sizeof(page_tabs[0]), "%s", tab);
        (void)snprintf(page_kind[np], sizeof(page_kind[0]), "%s", kind);
        if(jstr(p, "label") == NULL || jstr(p, "summary") == NULL) {
            return fail(err, errsz, "page %s needs label and summary", id);
        }
        page_listed[np] = false;
        np++;
        const char *source = req_str(p, "source", id, err, errsz);
        const char *builder = req_str(p, "builder", id, err, errsz);
        if(source == NULL || builder == NULL) return false;
        const char *tkey = jstr(p, "title_key");
        if(tkey != NULL && !catalog_has(en, tkey)) {
            return fail(err, errsz, "page %s title key '%s' missing in en",
                id, tkey);
        }
        if(tkey != NULL && !catalog_has(ru, tkey)) {
            return fail(err, errsz, "page %s title key '%s' missing in ru",
                id, tkey);
        }
        char *body = builder_body(ui_dir, source, builder, err, errsz);
        if(body == NULL) return false;
        char keys[UI_MAX_TOKENS][UI_TOKEN_MAX];
        char acts[UI_MAX_TOKENS][UI_TOKEN_MAX];
        size_t n_keys = 0, n_acts = 0;
        bool tok_ok = builder_tokens(body, keys, &n_keys, acts, &n_acts,
            err, errsz);
        free(body);
        if(!tok_ok) return false;
        if(!compare_token_set(jget(p, "controls"), keys, n_keys, id,
            "controls", en, ru, true, err, errsz)) return false;
        if(!compare_token_set(jget(p, "actions"), acts, n_acts, id,
            "actions", en, ru, false, err, errsz)) return false;
        (void)enm;
        (void)tab;
    }
    char page_enum[UI_MAX_PAGES][96], tab_enum[UI_MAX_PAGES][96];
    size_t n_pe = 0, n_te = 0;
    if(!collect_prefix(ui_header, "PAGE_", "PAGE_COUNT", page_enum, &n_pe,
        err, errsz)) return false;
    if(!collect_prefix(ui_header, "TAB_", "TAB_COUNT", tab_enum, &n_te,
        err, errsz)) return false;
    for(p = pages->child; p != NULL; p = p->next) {
        const char *enm = jstr(p, "enum");
        bool found = false;
        for(size_t i = 0; i < n_pe; i++) {
            if(strcmp(page_enum[i], enm) == 0) found = true;
        }
        if(!found) {
            return fail(err, errsz, "page %s has unknown enum %s",
                jstr(p, "id"), enm);
        }
    }
    if((size_t)hc_jarr_len(pages) != n_pe) {
        return fail(err, errsz, "model lists %zu pages but ui.h has %zu",
            (size_t)hc_jarr_len(pages), n_pe);
    }
    const hc_jnode *d;
    size_t dests_n = 0;
    for(d = dests->child; d != NULL; d = d->next) {
        if(dests_n++ >= UI_MAX_DEST) return fail(err, errsz, "too many destinations");
        const char *did = req_str(d, "id", "destination", err, errsz);
        const char *denum = req_str(d, "enum", did != NULL ? did : "dest",
            err, errsz);
        const char *lkey = req_str(d, "label_key",
            did != NULL ? did : "dest", err, errsz);
        const char *root = req_str(d, "root",
            did != NULL ? did : "dest", err, errsz);
        if(did == NULL || denum == NULL || lkey == NULL || root == NULL)
            return false;
        bool tab_found = false;
        for(size_t i = 0; i < n_te; i++) {
            if(strcmp(tab_enum[i], denum) == 0) tab_found = true;
        }
        if(!tab_found) {
            return fail(err, errsz, "destination %s has unknown enum %s",
                did, denum);
        }
        if(!catalog_has(en, lkey) || !catalog_has(ru, lkey)) {
            return fail(err, errsz, "destination %s label key '%s' missing",
                did, lkey);
        }
        const hc_jnode *plist = jget(d, "pages");
        if(plist == NULL || plist->type != HC_J_ARR || !find_page(pages, root)) {
            return fail(err, errsz, "destination %s has bad root or pages",
                did);
        }
        for(const hc_jnode *it = plist->child; it != NULL; it = it->next) {
            if(it->type != HC_J_STR || !find_page(pages, it->str)) {
                return fail(err, errsz, "destination %s lists unknown page",
                    did);
            }
            size_t pi = UI_MAX_PAGES;
            for(size_t k = 0; k < np; k++) {
                if(strcmp(page_ids[k], it->str) == 0) pi = k;
            }
            if(pi >= np) {
                return fail(err, errsz, "destination %s lists unknown page %s",
                    did, it->str);
            }
            if(strcmp(page_tabs[pi], did) != 0) {
                return fail(err, errsz, "page %s tab '%s' != destination %s",
                    it->str, page_tabs[pi], did);
            }
            if(strcmp(it->str, root) == 0) {
                if(strcmp(page_kind[pi], "root") != 0) {
                    return fail(err, errsz, "destination %s root is not a root page",
                        did);
                }
            }
            else if(strcmp(page_kind[pi], "detail") != 0) {
                return fail(err, errsz, "page %s must be detail or moved to root",
                    it->str);
            }
            if(page_listed[pi]) {
                return fail(err, errsz, "page %s is listed twice", it->str);
            }
            page_listed[pi] = true;
        }
    }
    if(dests_n != n_te) {
        return fail(err, errsz, "model lists %zu destinations but ui.h has %zu",
            dests_n, n_te);
    }
    for(size_t k = 0; k < np; k++) {
        if(!page_listed[k]) {
            return fail(err, errsz, "page %s is in no destination",
                page_ids[k]);
        }
    }
    return true;
}

/* ─────────────────────────── wireframe emitter ─────────────────────────── */

static bool put_indent(hc_buf *out, unsigned n)
{
    for(unsigned i = 0; i < n; i++) {
        if(!hc_buf_putc(out, ' ')) return false;
    }
    return true;
}

static bool put_wrapped(hc_buf *out, const char *text, unsigned indent)
{
    const size_t width = UI_PROSE_WIDTH;
    const size_t len = strlen(text);
    size_t pos = 0;
    bool first = true;
    while(pos < len) {
        if(!put_indent(out, indent)) return false;
        if(!first && text[pos] == ' ') pos++;
        size_t start = pos;
        size_t last_space = 0;
        bool have_space = false;
        while(pos < len && (size_t)(pos - start) < width) {
            if(text[pos] == ' ') {
                last_space = pos;
                have_space = true;
            }
            pos++;
        }
        if(pos < len) {
            if(have_space && last_space > start) pos = last_space;
            else while(pos > start && text[pos - 1] != ' ') pos--;
        }
        if(!hc_buf_putb(out, text + start, pos - start)) return false;
        if(!hc_buf_putc(out, '\n')) return false;
        first = false;
        while(pos < len && text[pos] == ' ') pos++;
    }
    if(!first) return true;
    return put_indent(out, indent) && hc_buf_putc(out, '\n');
}

static bool emit_field(hc_buf *out, const hc_jnode *n, unsigned indent,
    bool select, char *err, size_t errsz)
{
    const char *text = req_str(n, "text", "field", err, errsz);
    if(text == NULL) return false;
    if(strchr(text, '"') != NULL || strchr(text, '^') != NULL) {
        return fail(err, errsz, "field text contains a Salt delimiter");
    }
    const hc_jnode *wn = jget(n, "w");
    size_t width = 48;
    if(wn != NULL && wn->type == HC_J_NUM && wn->num > 0) {
        width = (size_t)wn->num;
    }
    const size_t tl = strlen(text);
    if(width < tl + 3u) width = tl + 3u;
    if(width > 160u) width = 160u;
    if(!put_indent(out, indent)) return false;
    char open = select ? '^' : '"';
    if(!hc_buf_putc(out, open)) return false;
    if(!hc_buf_putc(out, ' ')) return false;
    if(!hc_buf_puts(out, text)) return false;
    for(size_t i = tl + 1u; i < width; i++) {
        if(!hc_buf_putc(out, ' ')) return false;
    }
    if(!hc_buf_putc(out, open) || !hc_buf_putc(out, '\n')) return false;
    return true;
}

static bool emit_buttons(hc_buf *out, const hc_jnode *items,
    const char *after, unsigned indent, char *err, size_t errsz)
{
    if(!put_indent(out, indent)) return false;
    bool first = true;
    for(const hc_jnode *it = items->child; it != NULL; it = it->next) {
        if(it->type != HC_J_STR) {
            return fail(err, errsz, "button item must be a string");
        }
        if(!first && !hc_buf_putc(out, ' ')) return false;
        first = false;
        if(!hc_buf_putc(out, '[') || !hc_buf_putc(out, ' ')
            || !hc_buf_puts(out, it->str) || !hc_buf_puts(out, " ]")) {
            return false;
        }
    }
    if(after != NULL && after[0] != '\0') {
        if(!hc_buf_puts(out, "   ") || !hc_buf_puts(out, after)) return false;
    }
    return hc_buf_putc(out, '\n');
}

static bool emit_lines(hc_buf *out, const hc_jnode *lines, unsigned indent,
    bool allow_cards, char *err, size_t errsz);

static bool emit_card(hc_buf *out, const hc_jnode *n, unsigned indent,
    char *err, size_t errsz)
{
    const char *title = req_str(n, "title", "card", err, errsz);
    const hc_jnode *body = jget(n, "lines");
    if(title == NULL || body == NULL || body->type != HC_J_ARR) {
        return fail(err, errsz, "card needs title and lines array");
    }
    if(!put_indent(out, indent) || !hc_buf_puts(out, "{^ \"")
        || !hc_buf_puts(out, title) || !hc_buf_puts(out, "\"\n")) {
        return false;
    }
    if(!emit_lines(out, body, indent + 2u, false, err, errsz)) return false;
    if(!put_indent(out, indent) || !hc_buf_puts(out, "}\n")) return false;
    return true;
}

static bool emit_line(hc_buf *out, const hc_jnode *n, unsigned indent,
    bool allow_cards, char *err, size_t errsz)
{
    const char *t = req_str(n, "t", "line", err, errsz);
    if(t == NULL) return false;
    if(strcmp(t, "card") == 0) {
        if(!allow_cards) {
            return fail(err, errsz, "nested cards are not supported");
        }
        return emit_card(out, n, indent, err, errsz);
    }
    if(strcmp(t, "field") == 0) return emit_field(out, n, indent, false, err, errsz);
    if(strcmp(t, "select") == 0) return emit_field(out, n, indent, true, err, errsz);
    if(strcmp(t, "divider") == 0) {
        return put_indent(out, indent) && hc_buf_puts(out, "==\n");
    }
    if(strcmp(t, "buttons") == 0 || strcmp(t, "button") == 0) {
        const hc_jnode *items = jget(n, "items");
        const char *one = jstr(n, "text");
        const char *after = jstr(n, "after");
        if(strcmp(t, "button") == 0) {
            if(one == NULL) return fail(err, errsz, "button needs text");
            if(!put_indent(out, indent) || !hc_buf_puts(out, "[ ")
                || !hc_buf_puts(out, one) || !hc_buf_puts(out, " ]")) {
                return false;
            }
            if(after != NULL && after[0] != '\0'
                && (!hc_buf_puts(out, "   ") || !hc_buf_puts(out, after))) {
                return false;
            }
            return hc_buf_putc(out, '\n');
        }
        if(items == NULL || items->type != HC_J_ARR) {
            return fail(err, errsz, "buttons need an items array");
        }
        return emit_buttons(out, items, after, indent, err, errsz);
    }
    if(strcmp(t, "tabs") == 0) {
        const hc_jnode *items = jget(n, "items");
        const hc_jnode *act = jget(n, "active");
        long long active = act != NULL && act->type == HC_J_NUM ? act->num : -1;
        if(items == NULL || items->type != HC_J_ARR) {
            return fail(err, errsz, "tabs need an items array");
        }
        if(!put_indent(out, indent) || !hc_buf_puts(out, "{/ ")) return false;
        long long i = 0;
        for(const hc_jnode *it = items->child; it != NULL; it = it->next) {
            if(it->type != HC_J_STR) {
                return fail(err, errsz, "tab item must be a string");
            }
            if(i > 0 && !hc_buf_puts(out, " | ")) return false;
            if(i == active) {
                if(!hc_buf_puts(out, "[ ") || !hc_buf_puts(out, it->str)
                    || !hc_buf_puts(out, " ]")) return false;
            }
            else if(!hc_buf_puts(out, it->str)) return false;
            i++;
        }
        return hc_buf_puts(out, " }\n");
    }
    if(strcmp(t, "prose") == 0) {
        const char *text = req_str(n, "text", "prose", err, errsz);
        return text != NULL && put_wrapped(out, text, indent);
    }
    const char *text = req_str(n, "text", t, err, errsz);
    if(text == NULL) return false;
    if(!put_indent(out, indent)) return false;
    if(strcmp(t, "heading") == 0) {
        const char *color = jstr(n, "color");
        if(color != NULL && color[0] != '\0') {
            if(!hc_buf_puts(out, "<color:") || !hc_buf_puts(out, color)
                || !hc_buf_putc(out, '>')) return false;
        }
        if(!hc_buf_puts(out, "<b>") || !hc_buf_puts(out, text)) return false;
    }
    else if(strcmp(t, "muted") == 0) {
        if(!hc_buf_puts(out, "<color:gray>") || !hc_buf_puts(out, text))
            return false;
    }
    else if(strcmp(t, "orange") == 0) {
        if(!hc_buf_puts(out, "<color:orange>") || !hc_buf_puts(out, text))
            return false;
    }
    else if(strcmp(t, "teal") == 0) {
        if(!hc_buf_puts(out, "<color:teal>") || !hc_buf_puts(out, text))
            return false;
    }
    else if(strcmp(t, "green") == 0) {
        if(!hc_buf_puts(out, "<color:green>") || !hc_buf_puts(out, text))
            return false;
    }
    else if(strcmp(t, "red") == 0) {
        if(!hc_buf_puts(out, "<color:red>") || !hc_buf_puts(out, text))
            return false;
    }
    else if(strcmp(t, "text") == 0 || strcmp(t, "raw") == 0) {
        if(!hc_buf_puts(out, text)) return false;
    }
    else {
        return fail(err, errsz, "unknown wireframe line type '%s'", t);
    }
    return hc_buf_putc(out, '\n');
}

static bool emit_lines(hc_buf *out, const hc_jnode *lines, unsigned indent,
    bool allow_cards, char *err, size_t errsz)
{
    if(lines == NULL || lines->type != HC_J_ARR) {
        return fail(err, errsz, "expected a lines array");
    }
    for(const hc_jnode *n = lines->child; n != NULL; n = n->next) {
        if(n->type != HC_J_OBJ) {
            return fail(err, errsz, "wireframe line must be an object");
        }
        if(!emit_line(out, n, indent, allow_cards, err, errsz)) return false;
    }
    return true;
}

static bool emit_pane(hc_buf *out, const hc_jnode *pane, char *err,
    size_t errsz)
{
    const char *title = req_str(pane, "title", "pane", err, errsz);
    const hc_jnode *lines = jget(pane, "lines");
    if(title == NULL || lines == NULL) return false;
    if(strchr(title, '"') != NULL) {
        return fail(err, errsz, "pane title contains a quote: %s", title);
    }
    if(!hc_buf_puts(out, "  {^ \"") || !hc_buf_puts(out, title)
        || !hc_buf_puts(out, "\"\n")) return false;
    if(!emit_lines(out, lines, 4u, true, err, errsz)) return false;
    return true;
}

static bool emit_diagram(const hc_jnode *d, const char *out_dir,
    char *err, size_t errsz)
{
    const char *file = req_str(d, "file", "diagram", err, errsz);
    const char *title = req_str(d, "title", file != NULL ? file : "diagram",
        err, errsz);
    const char *header = jstr(d, "header");
    const char *footer = jstr(d, "footer");
    const hc_jnode *rows = jget(d, "rows");
    if(file == NULL || title == NULL || rows == NULL
        || rows->type != HC_J_ARR) {
        return fail(err, errsz, "diagram needs file, title and rows");
    }
    hc_buf out;
    if(!hc_buf_init(&out, 4096u)) return fail(err, errsz, "out of memory");
    bool ok = hc_buf_puts(&out, "@startsalt\ntitle ")
        && hc_buf_puts(&out, title) && hc_buf_putc(&out, '\n');
    if(ok && header != NULL && header[0] != '\0') {
        ok = hc_buf_puts(&out, "header ") && hc_buf_puts(&out, header)
            && hc_buf_putc(&out, '\n');
    }
    if(ok) ok = hc_buf_puts(&out, "{\n");
    for(const hc_jnode *row = rows->child; ok && row != NULL;
        row = row->next) {
        if(row->type != HC_J_ARR) {
            ok = fail(err, errsz, "%s: row must be an array", file);
            break;
        }
        const hc_jnode *cells = row->child;
        if(cells == NULL) continue;
        size_t idx = 0;
        for(const hc_jnode *cell = cells; cell != NULL; cell = cell->next) {
            if(cell->type != HC_J_OBJ) {
                ok = fail(err, errsz, "%s: cell must be an object", file);
                break;
            }
            if(idx == 0) {
                ok = emit_pane(&out, cell, err, errsz);
            }
            else {
                const char *title2 = jstr(cell, "title");
                const hc_jnode *lines = jget(cell, "lines");
                if(title2 == NULL || lines == NULL
                    || lines->type != HC_J_ARR) {
                    ok = fail(err, errsz, "%s: bad cell", file);
                    break;
                }
                if(strchr(title2, '"') != NULL) {
                    ok = fail(err, errsz, "%s: pane title has a quote", file);
                    break;
                }
                ok = hc_buf_puts(&out, "  } | {^ \"")
                    && hc_buf_puts(&out, title2)
                    && hc_buf_puts(&out, "\"\n")
                    && emit_lines(&out, lines, 4u, true, err, errsz);
            }
            idx++;
            if(!ok) break;
        }
        if(ok) ok = hc_buf_puts(&out, "  }\n");
    }
    if(ok) ok = hc_buf_puts(&out, "}\n");
    if(ok && footer != NULL && footer[0] != '\0') {
        ok = hc_buf_puts(&out, "footer ") && hc_buf_puts(&out, footer)
            && hc_buf_putc(&out, '\n');
    }
    if(ok) ok = hc_buf_puts(&out, "@endsalt\n");
    if(ok) {
        char path[1024];
        (void)snprintf(path, sizeof(path), "%s/%s.puml", out_dir, file);
        ok = put_file(path, out.data, out.len, err, errsz);
    }
    hc_buf_free(&out);
    return ok;
}

/* ─────────────────────────── README blocks ─────────────────────────── */

static const hc_jnode *find_page_node(const hc_jnode *pages, const char *id)
{
    for(const hc_jnode *p = pages->child; p != NULL; p = p->next) {
        const char *pid = jstr(p, "id");
        if(pid != NULL && strcmp(pid, id) == 0) return p;
    }
    return NULL;
}

static bool emit_status_block(const hc_jnode *model, hc_buf *out,
    char *err, size_t errsz)
{
    const char *status = req_str(model, "status", "model", err, errsz);
    const hc_jnode *intro = jget(model, "intro");
    if(status == NULL || intro == NULL || intro->type != HC_J_ARR
        || intro->child == NULL) {
        return fail(err, errsz, "model needs status and intro");
    }
    if(!hc_buf_puts(out, "Status: ") || !hc_buf_puts(out, status)
        || !hc_buf_puts(out, ". ")) return false;
    bool first = true;
    for(const hc_jnode *n = intro->child; n != NULL; n = n->next) {
        if(n->type != HC_J_STR) return fail(err, errsz, "intro must be strings");
        if(!first && !hc_buf_puts(out, "\n\n")) return false;
        first = false;
        if(!hc_buf_puts(out, n->str)) return false;
    }
    return hc_buf_putc(out, '\n');
}

static bool emit_view_block(const hc_jnode *model, hc_buf *out,
    char *err, size_t errsz)
{
    const hc_jnode *diagrams = jget(model, "diagrams");
    const hc_jnode *notes = jget(model, "view_note");
    if(diagrams == NULL || diagrams->type != HC_J_ARR) {
        return fail(err, errsz, "model needs diagrams array");
    }
    if(!hc_buf_puts(out, "| Area | Source | Rendered |\n"
        "| --- | --- | --- |\n")) return false;
    for(const hc_jnode *d = diagrams->child; d != NULL; d = d->next) {
        const char *file = jstr(d, "file");
        const char *area = jstr(d, "area");
        if(file == NULL || area == NULL) {
            return fail(err, errsz, "diagram needs file and area");
        }
        if(!hc_buf_puts(out, "| ") || !hc_buf_puts(out, area)
            || !hc_buf_puts(out, " | `") || !hc_buf_puts(out, file)
            || !hc_buf_puts(out, ".puml` | ![") || !hc_buf_puts(out, file)
            || !hc_buf_puts(out, "](") || !hc_buf_puts(out, file)
            || !hc_buf_puts(out, ".svg) |\n")) return false;
    }
    if(notes != NULL && notes->type == HC_J_ARR) {
        if(!hc_buf_putc(out, '\n')) return false;
        bool first = true;
        for(const hc_jnode *n = notes->child; n != NULL; n = n->next) {
            if(n->type != HC_J_STR) return fail(err, errsz, "view_note strings");
            if(!first && !hc_buf_putc(out, '\n')) return false;
            first = false;
            if(!hc_buf_puts(out, n->str)) return false;
        }
        if(!hc_buf_putc(out, '\n')) return false;
    }
    return true;
}

static bool emit_snapshot_block(const hc_jnode *model, const hc_jnode *ru,
    hc_buf *out, char *err, size_t errsz)
{
    const hc_jnode *pages = jget(model, "pages");
    const hc_jnode *dests = jget(model, "destinations");
    const hc_jnode *facts = jget(model, "facts");
    const char *date = req_str(model, "date", "model", err, errsz);
    const char *version = req_str(model, "version", "model", err, errsz);
    const hc_jnode *intro = jget(model, "snapshot_intro");
    if(date == NULL || version == NULL || pages == NULL || dests == NULL
        || facts == NULL || intro == NULL || intro->type != HC_J_ARR) {
        return fail(err, errsz, "model snapshot fields incomplete");
    }
    if(!hc_buf_puts(out, "## As-built snapshot (") || !hc_buf_puts(out, date)
        || !hc_buf_puts(out, ", ") || !hc_buf_puts(out, version)
        || !hc_buf_puts(out, ")\n\n")) return false;
    bool first = true;
    for(const hc_jnode *n = intro->child; n != NULL; n = n->next) {
        if(n->type != HC_J_STR) return fail(err, errsz, "snapshot_intro strings");
        if(!first && !hc_buf_puts(out, "\n\n")) return false;
        first = false;
        if(!hc_buf_puts(out, n->str)) return false;
    }
    if(!hc_buf_puts(out, "\n\n### Destinations and pages\n\n"
        "| Destination | Root | Pages above the root |\n"
        "| --- | --- | --- |\n")) return false;
    for(const hc_jnode *d = dests->child; d != NULL; d = d->next) {
        const char *lkey = jstr(d, "label_key");
        const char *en_name = jstr(d, "name");
        const char *root = jstr(d, "root");
        const hc_jnode *plist = jget(d, "pages");
        const char *label = lkey != NULL ? catalog_text(ru, lkey) : NULL;
        if(label == NULL || en_name == NULL || root == NULL || plist == NULL) {
            return fail(err, errsz, "destination metadata incomplete");
        }
        const hc_jnode *rp = find_page_node(pages, root);
        if(rp == NULL) return fail(err, errsz, "missing root page %s", root);
        const char *rsum = jstr(rp, "summary");
        if(rsum == NULL) return fail(err, errsz, "page %s has no summary", root);
        if(!hc_buf_puts(out, "| ") || !hc_buf_puts(out, label)
            || !hc_buf_puts(out, " (") || !hc_buf_puts(out, en_name)
            || !hc_buf_puts(out, ") | ") || !hc_buf_puts(out, rsum)
            || !hc_buf_puts(out, " | ")) return false;
        bool pfirst = true;
        for(const hc_jnode *it = plist->child; it != NULL; it = it->next) {
            if(it->type != HC_J_STR) return fail(err, errsz, "bad page ref");
            if(strcmp(it->str, root) == 0) continue;
            const hc_jnode *pg = find_page_node(pages, it->str);
            const char *pl = pg != NULL ? jstr(pg, "label") : NULL;
            const char *ps = pg != NULL ? jstr(pg, "summary") : NULL;
            if(pl == NULL || ps == NULL) {
                return fail(err, errsz, "page %s needs label and summary",
                    it->str);
            }
            if(!pfirst && !hc_buf_puts(out, "; ")) return false;
            pfirst = false;
            if(!hc_buf_puts(out, pl) || !hc_buf_puts(out, " (")
                || !hc_buf_puts(out, ps) || !hc_buf_putc(out, ')'))
                return false;
        }
        if(!hc_buf_puts(out, " |\n")) return false;
    }
    if(!hc_buf_puts(out, "\n### Behavioural facts\n\n")) return false;
    for(const hc_jnode *f = facts->child; f != NULL; f = f->next) {
        const char *ft = jstr(f, "title");
        const char *fx = jstr(f, "text");
        if(ft == NULL || fx == NULL) {
            return fail(err, errsz, "fact needs title and text");
        }
        if(!hc_buf_puts(out, "- **") || !hc_buf_puts(out, ft)
            || !hc_buf_puts(out, "**: ") || !hc_buf_puts(out, fx)
            || !hc_buf_putc(out, '\n')) return false;
    }
    return true;
}

static bool make_block(const char *name, const hc_jnode *model,
    const hc_jnode *ru, hc_buf *out, char *err, size_t errsz)
{
    if(strcmp(name, "status") == 0) return emit_status_block(model, out, err, errsz);
    if(strcmp(name, "view") == 0) return emit_view_block(model, out, err, errsz);
    if(strcmp(name, "snapshot") == 0)
        return emit_snapshot_block(model, ru, out, err, errsz);
    return fail(err, errsz, "unknown README block '%s'", name);
}

static bool update_readme(const char *readme_path, const hc_jnode *model,
    const hc_jnode *ru, char *err, size_t errsz)
{
    size_t len = 0;
    char *src = read_file(readme_path, &len, err, errsz);
    if(src == NULL) return false;
    hc_buf out;
    if(!hc_buf_init(&out, len + 8192u)) {
        free(src);
        return fail(err, errsz, "out of memory");
    }
    bool ok = true;
    bool seen[3] = { false, false, false };
    size_t pos = 0;
    while(ok && pos < len) {
        const char *begin = strstr(src + pos, "<!-- ui-model:begin ");
        if(begin == NULL) {
            ok = hc_buf_putb(&out, src + pos, len - pos);
            break;
        }
        const size_t at = (size_t)(begin - src);
        ok = hc_buf_putb(&out, src + pos, at - pos);
        const char *name_start = begin + strlen("<!-- ui-model:begin ");
        const char *name_end = strstr(name_start, " -->");
        if(!ok || name_end == NULL) {
            ok = fail(err, errsz, "malformed begin marker in %s", readme_path);
            break;
        }
        const size_t nlen = (size_t)(name_end - name_start);
        char name[32];
        if(nlen >= sizeof(name)) {
            ok = fail(err, errsz, "README block name too long");
            break;
        }
        memcpy(name, name_start, nlen);
        name[nlen] = '\0';
        int idx = strcmp(name, "status") == 0 ? 0
            : (strcmp(name, "view") == 0 ? 1
                : (strcmp(name, "snapshot") == 0 ? 2 : -1));
        if(idx < 0) {
            ok = fail(err, errsz, "unknown README block '%s'", name);
            break;
        }
        if(seen[idx]) {
            ok = fail(err, errsz, "duplicate README block '%s'", name);
            break;
        }
        seen[idx] = true;
        const char *line_end = strchr(name_end, '\n');
        if(line_end == NULL) {
            ok = fail(err, errsz, "unterminated begin marker");
            break;
        }
        char end_marker[96];
        (void)snprintf(end_marker, sizeof(end_marker),
            "<!-- ui-model:end %s -->", name);
        const char *end = strstr(line_end + 1u, end_marker);
        if(end == NULL) {
            ok = fail(err, errsz, "missing end marker for '%s'", name);
            break;
        }
        ok = hc_buf_putb(&out, begin, (size_t)(line_end + 1 - begin));
        hc_buf block;
        block.data = NULL;
        block.len = 0;
        block.cap = 0;
        if(ok && !hc_buf_init(&block, 2048u)) ok = false;
        if(ok) ok = make_block(name, model, ru, &block, err, errsz);
        if(ok) ok = hc_buf_putb(&out, block.data, block.len);
        if(ok) ok = hc_buf_puts(&out, end_marker);
        if(block.data != NULL) hc_buf_free(&block);
        pos = (size_t)(end - src) + strlen(end_marker);
    }
    if(ok && (!seen[0] || !seen[1] || !seen[2])) {
        ok = fail(err, errsz, "README is missing generated marker blocks");
    }
    if(ok) ok = put_file(readme_path, out.data, out.len, err, errsz);
    hc_buf_free(&out);
    free(src);
    return ok;
}

/* ─────────────────────────── entry point ─────────────────────────── */

static const char *arg(int argc, char **argv, const char *name)
{
    for(int i = 1; i + 1 < argc; i++) {
        if(strcmp(argv[i], name) == 0) return argv[i + 1];
    }
    return NULL;
}

int main(int argc, char **argv)
{
    const char *model_path = arg(argc, argv, "--model");
    const char *cat_dir = arg(argc, argv, "--catalogs");
    const char *ui_dir = arg(argc, argv, "--ui");
    const char *header = arg(argc, argv, "--ui-header");
    const char *out_dir = arg(argc, argv, "--out");
    const char *readme = arg(argc, argv, "--readme");
    char err[512] = "";
    if(model_path == NULL || cat_dir == NULL || ui_dir == NULL
        || out_dir == NULL || readme == NULL) {
        (void)fprintf(stderr,
            "usage: uigen --model FILE --catalogs DIR --ui DIR\n"
            "             --ui-header FILE --out DIR --readme FILE\n");
        return 2;
    }
    hc_arena arena;
    if(!hc_arena_init(&arena, 16u * 1024u, 16u * 1024u * 1024u)) {
        (void)fprintf(stderr, "uigen: out of memory\n");
        return 1;
    }
    size_t len = 0;
    char *text = read_file(model_path, &len, err, sizeof(err));
    if(text == NULL) {
        (void)fprintf(stderr, "uigen: %s\n", err);
        hc_arena_free(&arena);
        return 1;
    }
    hc_jnode *model = hc_json_parse(&arena, text, len, err, sizeof(err));
    free(text);
    if(model == NULL || model->type != HC_J_OBJ) {
        (void)fprintf(stderr, "uigen: %s: %s\n", model_path,
            err[0] != '\0' ? err : "not a JSON object");
        hc_arena_free(&arena);
        return 1;
    }
    char path[1024];
    hc_jnode *cats[2] = { NULL, NULL };
    const char *langs[2] = { "en", "ru" };
    bool ok = true;
    for(int i = 0; ok && i < 2; i++) {
        (void)snprintf(path, sizeof(path), "%s/%s.json", cat_dir, langs[i]);
        size_t clen = 0;
        char *ctext = read_file(path, &clen, err, sizeof(err));
        if(ctext == NULL) {
            ok = false;
            break;
        }
        cats[i] = hc_json_parse(&arena, ctext, clen, err, sizeof(err));
        free(ctext);
        if(cats[i] == NULL) ok = false;
    }
    if(ok) ok = catalogs_same(cats[0], cats[1], err, sizeof(err));
    if(ok) {
        ok = validate_pages(model, cats[0], cats[1], ui_dir, header,
            err, sizeof(err));
        if(ok) ok = scan_ui_catalogs(ui_dir, cats[0], cats[1], err, sizeof(err));
    }
    const hc_jnode *diagrams = jget(model, "diagrams");
    if(ok && (diagrams == NULL || diagrams->type != HC_J_ARR)) {
        ok = fail(err, sizeof(err), "model needs diagrams array");
    }
    if(ok) {
        for(const hc_jnode *d = diagrams->child; ok && d != NULL;
            d = d->next) {
            ok = emit_diagram(d, out_dir, err, sizeof(err));
        }
    }
    if(ok) ok = update_readme(readme, model, cats[1], err, sizeof(err));
    if(!ok) {
        (void)fprintf(stderr, "uigen: %s\n", err);
        hc_arena_free(&arena);
        return 1;
    }
    hc_arena_free(&arena);
    return 0;
}
