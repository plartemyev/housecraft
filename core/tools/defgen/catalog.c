/* catalog.c — the message catalogs (09 §3): one JSON file per language in
 * core/catalogs, key → text or key → {plural category: text}. The
 * generator checks them against each other and emits them as tables in
 * gen/hc_catalogs.c, which core/src/hc_i18n.c reads.
 *
 * Rules checked here: every catalog has the same keys; a value is a
 * non-empty string or an object of plural categories (zero, one, two,
 * few, many, other) with "other"; every text of a key uses the same named
 * placeholders ({name}); keys are stable identifiers, never prose.
 */
#include "defgen.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAT_MAX_LANGS 8
#define CAT_MAX_KEYS 1024
#define CAT_KEY_MAX 96
#define CAT_LANG_MAX 16
#define CAT_PLURAL_MAX 8
#define CAT_TEXTS_PER_KEY 24
#define CAT_TEXT_MAX 1024
#define CAT_PLACEHOLDERS 8
#define CAT_PH_NAME 32

typedef struct {
	char cat[CAT_PLURAL_MAX];
	char *text;
} cat_text_t;

typedef struct {
	char key[CAT_KEY_MAX];
	char lang[CAT_LANG_MAX];
	cat_text_t t[CAT_TEXTS_PER_KEY];
	int n;
} cat_entry_t;

typedef struct {
	char langs[CAT_MAX_LANGS][CAT_LANG_MAX];
	int n_langs;
	cat_entry_t keys[CAT_MAX_KEYS];
	int n_keys;
	hc_arena arena;
} cat_ctx_t;

static const char *const CATEGORIES[] = {
	"zero", "one", "two", "few", "many", "other"
};

static bool category_ok(const char *s)
{
	for(size_t i = 0; i < sizeof(CATEGORIES) / sizeof(CATEGORIES[0]); i++) {
		if(strcmp(s, CATEGORIES[i]) == 0) {
			return true;
		}
	}
	return false;
}

static int category_index(const char *s)
{
	for(size_t i = 0; i < sizeof(CATEGORIES) / sizeof(CATEGORIES[0]); i++) {
		if(strcmp(s, CATEGORIES[i]) == 0) {
			return (int)i;
		}
	}
	return 999;
}

static bool key_ok(const char *s)
{
	if(s[0] == '\0' || strlen(s) >= CAT_KEY_MAX) {
		return false;
	}
	for(size_t i = 0; s[i] != '\0'; i++) {
		const char c = s[i];
		if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
			|| c == '.' || c == '_' || c == '-') {
			continue;
		}
		return false;
	}
	return true;
}

/* Collect the names in {braces} of a text into a sorted unique list; -1
 * when a brace is malformed. */
static int placeholders(const char *text, char out[CAT_PLACEHOLDERS][CAT_PH_NAME])
{
	const size_t len = strlen(text);
	int n = 0;

	for(size_t i = 0; i < len; i++) {
		if(text[i] != '{') {
			continue;
		}
		size_t j = i + 1u;
		while(j < len && text[j] != '}' && j - i - 1u < CAT_PH_NAME - 1u) {
			j++;
		}
		if(j >= len || text[j] != '}' || j == i + 1u) {
			return -1;
		}
		const size_t k = j - i - 1u;
		char name[CAT_PH_NAME];
		memcpy(name, text + i + 1u, k);
		name[k] = '\0';
		for(size_t c = 0; c < k; c++) {
			const char ch = name[c];
			if(!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
				|| (ch >= '0' && ch <= '9') || ch == '_')) {
				return -1;
			}
		}
		bool seen = false;
		for(int p = 0; p < n && p < CAT_PLACEHOLDERS; p++) {
			if(strncmp(out[p], name, CAT_PH_NAME) == 0) {
				seen = true;
			}
		}
		if(!seen) {
			if(n >= CAT_PLACEHOLDERS) {
				return -1;
			}
			memcpy(out[n++], name, k + 1u);
		}
		i = j;
	}
	for(int a = 0; a < n; a++) {
		for(int b = a + 1; b < n; b++) {
			if(strcmp(out[b], out[a]) < 0) {
				char tmp[CAT_PH_NAME];
				memcpy(tmp, out[a], sizeof(tmp));
				memcpy(out[a], out[b], sizeof(tmp));
				memcpy(out[b], tmp, sizeof(tmp));
			}
		}
	}
	return n;
}

static char *arena_copy(cat_ctx_t *c, const char *s, size_t n)
{
	char *p = hc_arena_alloc(&c->arena, n + 1u);

	if(p == NULL) {
		return NULL;
	}
	memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

static bool load_root(cat_ctx_t *c, const char *path, const char *lang,
	const hc_jnode *root, char *err, size_t errsz)
{
	if(root->type != HC_J_OBJ) {
		(void)snprintf(err, errsz, "%s: a catalog must be a JSON object", path);
		return false;
	}
	for(const hc_jnode *kv = root->child; kv != NULL; kv = kv->next) {
		if(kv->key == NULL || !key_ok(kv->key)) {
			(void)snprintf(err, errsz, "%s: bad key '%.80s'", path,
				kv->key != NULL ? kv->key : "");
			return false;
		}
		if(c->n_keys >= CAT_MAX_KEYS) {
			(void)snprintf(err, errsz, "%s: too many catalog keys", path);
			return false;
		}
		cat_entry_t *e = &c->keys[c->n_keys++];
		memset(e, 0, sizeof(*e));
		memcpy(e->key, kv->key, strlen(kv->key) + 1u);
		memcpy(e->lang, lang, strlen(lang) + 1u);
		if(kv->type == HC_J_STR) {
			if(kv->str_len == 0) {
				(void)snprintf(err, errsz, "%s: %s is empty", path, kv->key);
				return false;
			}
			e->t[0].text = arena_copy(c, kv->str, kv->str_len);
			if(e->t[0].text == NULL) {
				(void)snprintf(err, errsz, "catalog: out of memory");
				return false;
			}
			e->n = 1;
		} else if(kv->type == HC_J_OBJ) {
			for(const hc_jnode *cat = kv->child; cat != NULL; cat = cat->next) {
				if(cat->key == NULL || !category_ok(cat->key)) {
					(void)snprintf(err, errsz, "%s: %s has a bad plural category",
						path, kv->key);
					return false;
				}
				if(cat->type != HC_J_STR || cat->str_len == 0) {
					(void)snprintf(err, errsz, "%s: %s.%s must be a non-empty string",
						path, kv->key, cat->key);
					return false;
				}
				if(e->n >= CAT_TEXTS_PER_KEY) {
					(void)snprintf(err, errsz, "%s: %s has too many plural forms",
						path, kv->key);
					return false;
				}
				memcpy(e->t[e->n].cat, cat->key, strlen(cat->key) + 1u);
				e->t[e->n].text = arena_copy(c, cat->str, cat->str_len);
				if(e->t[e->n].text == NULL) {
					(void)snprintf(err, errsz, "catalog: out of memory");
					return false;
				}
				e->n++;
			}
			bool other = false;
			for(int i = 0; i < e->n; i++) {
				if(strcmp(e->t[i].cat, "other") == 0) {
					other = true;
				}
			}
			if(!other) {
				(void)snprintf(err, errsz, "%s: %s has no 'other' plural form",
					path, kv->key);
				return false;
			}
		} else {
			(void)snprintf(err, errsz, "%s: %s must be a string or plural map", path,
				kv->key);
			return false;
		}
	}
	return true;
}

static void sort_entries(cat_ctx_t *c)
{
	for(int i = 0; i < c->n_keys; i++) {
		for(int j = i + 1; j < c->n_keys; j++) {
			int cmp = strcmp(c->keys[j].key, c->keys[i].key);
			if(cmp == 0) {
				cmp = strcmp(c->keys[j].lang, c->keys[i].lang);
			}
			if(cmp < 0) {
				cat_entry_t tmp = c->keys[i];
				c->keys[i] = c->keys[j];
				c->keys[j] = tmp;
			}
		}
	}
	for(int i = 0; i < c->n_keys; i++) {
		cat_entry_t *e = &c->keys[i];
		for(int a = 0; a < e->n; a++) {
			for(int b = a + 1; b < e->n; b++) {
				if(category_index(e->t[b].cat) < category_index(e->t[a].cat)) {
					cat_text_t tmp = e->t[a];
					e->t[a] = e->t[b];
					e->t[b] = tmp;
				}
			}
		}
	}
}

static const cat_entry_t *find_entry(const cat_ctx_t *c, const char *key,
	const char *lang)
{
	for(int j = 0; j < c->n_keys; j++) {
		if(strcmp(c->keys[j].key, key) == 0
			&& strcmp(c->keys[j].lang, lang) == 0) {
			return &c->keys[j];
		}
	}
	return NULL;
}

static bool check_catalogs(const cat_ctx_t *c, char *err, size_t errsz)
{
	for(int i = 0; i < c->n_keys; i++) {
		const cat_entry_t *e = &c->keys[i];
		char want[CAT_PLACEHOLDERS][CAT_PH_NAME];
		const int nw = placeholders(e->t[0].text, want);
		if(nw < 0) {
			(void)snprintf(err, errsz, "catalog: bad placeholder in '%s' (%s)",
				e->key, e->lang);
			return false;
		}
		for(int l = 0; l < c->n_langs; l++) {
			const cat_entry_t *other = find_entry(c, e->key, c->langs[l]);
			if(other == NULL) {
				(void)snprintf(err, errsz, "catalog: key '%s' is missing in '%s'",
					e->key, c->langs[l]);
				return false;
			}
			for(int t = 0; t < other->n; t++) {
				char got[CAT_PLACEHOLDERS][CAT_PH_NAME];
				const int ng = placeholders(other->t[t].text, got);
				if(ng != nw) {
					(void)snprintf(err, errsz,
						"catalog: placeholders of '%s' differ between languages",
						e->key);
					return false;
				}
				for(int p = 0; p < ng; p++) {
					if(strcmp(want[p], got[p]) != 0) {
						(void)snprintf(err, errsz,
							"catalog: placeholders of '%s' differ between languages",
							e->key);
						return false;
					}
				}
			}
		}
	}
	return true;
}

/* Append s as a C string literal, quotes included. UTF-8 passes through. */
static bool put_cstr(hc_buf *b, const char *s)
{
	if(!hc_buf_putc(b, '"')) {
		return false;
	}
	for(size_t i = 0; s[i] != '\0'; i++) {
		const unsigned char c = (unsigned char)s[i];
		char esc[8];
		if(c == '\\' || c == '"') {
			if(!hc_buf_putc(b, '\\') || !hc_buf_putc(b, (char)c)) {
				return false;
			}
		} else if(c == '\n') {
			if(!hc_buf_puts(b, "\\n")) {
				return false;
			}
		} else if(c == '\r') {
			if(!hc_buf_puts(b, "\\r")) {
				return false;
			}
		} else if(c == '\t') {
			if(!hc_buf_puts(b, "\\t")) {
				return false;
			}
		} else if(c < 32u) {
			(void)snprintf(esc, sizeof(esc), "\\%03o", (unsigned)c);
			if(!hc_buf_puts(b, esc)) {
				return false;
			}
		} else if(!hc_buf_putc(b, (char)c)) {
			return false;
		}
	}
	return hc_buf_putc(b, '"');
}

static bool append_int(hc_buf *b, const char *prefix, int n, const char *suffix)
{
	char tmp[64];

	(void)snprintf(tmp, sizeof(tmp), "%s%d%s", prefix, n, suffix);
	return hc_buf_puts(b, tmp);
}

/* Read the catalog files in dir, validate and write gen/hc_catalogs.{h,c}. */
bool dcat_emit(const char *dir, const char *gen_dir, char *err, size_t errsz)
{
	DIR *d = NULL;
	struct dirent *ent;
	struct {
		char lang[CAT_LANG_MAX];
		char path[1024];
	} files[CAT_MAX_LANGS];
	int n_files = 0;
	cat_ctx_t c;
	hc_buf h, cs;
	bool ok = false;
	bool h_init = false, cs_init = false;
	char path[1024];

	if(err != NULL && errsz > 0) {
		err[0] = '\0';
	}
	memset(&c, 0, sizeof(c));
	h.data = NULL;
	cs.data = NULL;
	if(!hc_arena_init(&c.arena, 64u * 1024u, 8u * 1024u * 1024u)) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		return false;
	}
	d = opendir(dir);
	if(d == NULL) {
		(void)snprintf(err, errsz, "catalog: cannot open %s", dir);
		goto done;
	}
	while((ent = readdir(d)) != NULL) {
		const size_t len = strlen(ent->d_name);
		if(len <= 5u || strcmp(ent->d_name + len - 5u, ".json") != 0) {
			continue;
		}
		if(n_files >= CAT_MAX_LANGS) {
			(void)snprintf(err, errsz, "catalog: too many languages in %s", dir);
			goto done;
		}
		const size_t stem = len - 5u;
		if(stem >= CAT_LANG_MAX) {
			(void)snprintf(err, errsz, "catalog: language name too long: %s",
				ent->d_name);
			goto done;
		}
		memcpy(files[n_files].lang, ent->d_name, stem);
		files[n_files].lang[stem] = '\0';
		(void)snprintf(files[n_files].path, sizeof(files[n_files].path), "%s/%s",
			dir, ent->d_name);
		n_files++;
	}
	for(int i = 0; i < n_files; i++) {
		for(int j = i + 1; j < n_files; j++) {
			if(strcmp(files[j].lang, files[i].lang) < 0) {
				char tl[CAT_LANG_MAX], tp[1024];
				memcpy(tl, files[i].lang, sizeof(tl));
				memcpy(tp, files[i].path, sizeof(tp));
				memcpy(files[i].lang, files[j].lang, sizeof(tl));
				memcpy(files[i].path, files[j].path, sizeof(tp));
				memcpy(files[j].lang, tl, sizeof(tl));
				memcpy(files[j].path, tp, sizeof(tp));
			}
		}
	}
	if(n_files == 0) {
		(void)snprintf(err, errsz, "catalog: no catalogs in %s", dir);
		goto done;
	}
	for(int i = 0; i < n_files; i++) {
		memcpy(c.langs[i], files[i].lang, strlen(files[i].lang) + 1u);
		c.n_langs = i + 1;
		size_t len = 0;
		char *text = d_read_file(files[i].path, &len, err, errsz);
		if(text == NULL) {
			goto done;
		}
		char jerr[D_MAX_ERR];
		hc_jnode *root = hc_json_parse(&c.arena, text, len, jerr, sizeof(jerr));
		free(text);
		if(root == NULL) {
			(void)snprintf(err, errsz, "%s: %s", files[i].path, jerr);
			goto done;
		}
		if(!load_root(&c, files[i].path, files[i].lang, root, err, errsz)) {
			goto done;
		}
	}
	sort_entries(&c);
	if(!check_catalogs(&c, err, errsz)) {
		goto done;
	}
	if(!hc_buf_init(&h, 4096u)) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	h_init = true;
	if(!hc_buf_init(&cs, 32768u)) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	cs_init = true;
	if(!hc_buf_puts(&h,
		"/* hc_catalogs.h — generated from core/catalogs by defgen (09 §3).\n"
		" * Do not edit; run the generator. */\n"
		"#ifndef HC_CATALOGS_H\n#define HC_CATALOGS_H\n\n"
		"#include <stddef.h>\n\n"
		"typedef struct {\n"
		"\tconst char *key;\n\tconst char *lang;\n"
		"\tconst char *plural; /* empty for a plain string */\n"
		"\tconst char *text;\n} hc_catalog_entry;\n\n"
		"extern const hc_catalog_entry hc_catalog_entries[];\n"
		"extern const size_t hc_catalog_entries_n;\n"
		"extern const char *const hc_catalog_langs[];\n"
		"extern const size_t hc_catalog_langs_n;\n"
		"extern const char *const hc_catalog_keys[];\n"
		"extern const size_t hc_catalog_keys_n;\n\n"
		"#endif /* HC_CATALOGS_H */\n")) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	if(!hc_buf_puts(&cs,
		"/* hc_catalogs.c — generated from core/catalogs by defgen (09 §3).\n"
		" * Do not edit; run the generator. */\n"
		"#include \"hc_catalogs.h\"\n\n"
		"const char *const hc_catalog_langs[] = {\n")) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	for(int i = 0; i < c.n_langs; i++) {
		if(!hc_buf_puts(&cs, "\t") || !put_cstr(&cs, c.langs[i])
			|| !hc_buf_puts(&cs, ",\n")) {
			(void)snprintf(err, errsz, "catalog: out of memory");
			goto done;
		}
	}
	if(!hc_buf_puts(&cs, "};\n")
		|| !append_int(&cs, "const size_t hc_catalog_langs_n = ", c.n_langs, ";\n\n")
		|| !hc_buf_puts(&cs, "const hc_catalog_entry hc_catalog_entries[] = {\n")) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	int n_entries = 0;
	for(int i = 0; i < c.n_keys; i++) {
		const cat_entry_t *e = &c.keys[i];
		for(int t = 0; t < e->n; t++) {
			if(!hc_buf_puts(&cs, "\t{") || !put_cstr(&cs, e->key)
				|| !hc_buf_puts(&cs, ", ") || !put_cstr(&cs, e->lang)
				|| !hc_buf_puts(&cs, ", ") || !put_cstr(&cs, e->t[t].cat)
				|| !hc_buf_puts(&cs, ", ") || !put_cstr(&cs, e->t[t].text)
				|| !hc_buf_puts(&cs, "},\n")) {
				(void)snprintf(err, errsz, "catalog: out of memory");
				goto done;
			}
			n_entries++;
		}
	}
	if(!hc_buf_puts(&cs, "};\n")
		|| !append_int(&cs, "const size_t hc_catalog_entries_n = ", n_entries,
			";\n\n")
		|| !hc_buf_puts(&cs, "const char *const hc_catalog_keys[] = {\n")) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	int n_keys = 0;
	const char *last_key = NULL;
	for(int i = 0; i < c.n_keys; i++) {
		const cat_entry_t *e = &c.keys[i];
		if(last_key != NULL && strcmp(last_key, e->key) == 0) {
			continue;
		}
		last_key = e->key;
		if(!hc_buf_puts(&cs, "\t") || !put_cstr(&cs, e->key)
			|| !hc_buf_puts(&cs, ",\n")) {
			(void)snprintf(err, errsz, "catalog: out of memory");
			goto done;
		}
		n_keys++;
	}
	if(!hc_buf_puts(&cs, "};\n")
		|| !append_int(&cs, "const size_t hc_catalog_keys_n = ", n_keys, ";\n")) {
		(void)snprintf(err, errsz, "catalog: out of memory");
		goto done;
	}
	(void)snprintf(path, sizeof(path), "%s/hc_catalogs.h", gen_dir);
	if(!d_write_file(path, h.data, h.len, err, errsz)) {
		goto done;
	}
	(void)snprintf(path, sizeof(path), "%s/hc_catalogs.c", gen_dir);
	if(!d_write_file(path, cs.data, cs.len, err, errsz)) {
		goto done;
	}
	ok = true;

done:
	if(d != NULL) {
		closedir(d);
	}
	if(h_init) {
		hc_buf_free(&h);
	}
	if(cs_init) {
		hc_buf_free(&cs);
	}
	hc_arena_free(&c.arena);
	return ok;
}
