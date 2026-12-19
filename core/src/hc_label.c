/* hc_label.c — see hc_label.h. */

#include "hc_label.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hc_valid.h"
#include "qrcodegen.h"

#define LABEL_MAX_DEPTH 24u
#define LABEL_TEXT 512u

static bool copy_text(char *dst, size_t cap, const char *src)
{
	const size_t n = strlen(src);

	if(n + 1u > cap) {
		return false;
	}
	memcpy(dst, src, n + 1u);
	return true;
}

typedef struct {
	char out[1024];
	bool found;
	bool overflow;
} text_row;

static bool text_row_cb(void *v, hc_stmt *st)
{
	text_row *r = v;
	const char *t = hc_stmt_text(st, 0);

	if(t != NULL && !r->found) {
		if(!copy_text(r->out, sizeof(r->out), t)) {
			r->overflow = true;
		}
		else {
			r->found = true;
		}
	}
	return true;
}

static bool setting_text(hc_store *s, const char *key, char *out, size_t cap)
{
	text_row r;
	const char *args[1] = { key };

	memset(&r, 0, sizeof(r));
	if(!hc_store_read(s,
		"SELECT json_extract(value, '$') FROM setting WHERE key = ?1",
		args, 1u, text_row_cb, &r)) {
		return false;
	}
	if(!r.found || r.overflow) {
		return false;
	}
	return copy_text(out, cap, r.out);
}

bool hc_label_language(hc_store *s, char out[16])
{
	char tmp[64];

	assert(s != NULL);
	assert(out != NULL);
	if(setting_text(s, "label_language", tmp, sizeof(tmp))
		&& hc_valid_lang(tmp)) {
		return copy_text(out, 16u, tmp);
	}
	text_row r;
	memset(&r, 0, sizeof(r));
	if(hc_store_read(s,
		"SELECT json_extract(value, '$[0]') FROM setting WHERE key = 'languages'",
		NULL, 0, text_row_cb, &r) && r.found && hc_valid_lang(r.out)) {
		return copy_text(out, 16u, r.out);
	}
	return copy_text(out, 16u, "en");
}

static bool location_name(hc_store *s, const char *id, const char *lang,
	char *out, size_t cap)
{
	text_row r;
	const char *args[2] = { id, lang };

	memset(&r, 0, sizeof(r));
	if(!hc_store_read(s,
		"SELECT text FROM translation WHERE entity = 'location'"
		" AND entity_id = ?1 AND field = 'name' AND lang = ?2 LIMIT 1",
		args, 2u, text_row_cb, &r) || !r.found || r.overflow) {
		return false;
	}
	return copy_text(out, cap, r.out);
}

typedef struct {
	char code[32];
	char parent[HC_ID_TEXT];
	bool live;
} loc_row;

static bool loc_row_cb(void *v, hc_stmt *st)
{
	loc_row *r = v;
	const char *code = hc_stmt_text(st, 0);
	const char *parent = hc_stmt_text(st, 1);

	if(code != NULL && parent != NULL && copy_text(r->code, sizeof(r->code), code)
		&& copy_text(r->parent, sizeof(r->parent), parent)) {
		r->live = true;
	}
	return true;
}

static bool xml_escape(hc_buf *b, const char *s)
{
	for(size_t i = 0; s[i] != '\0'; i++) {
		const char *rep = NULL;
		switch(s[i]) {
		case '&': rep = "&amp;"; break;
		case '<': rep = "&lt;"; break;
		case '>': rep = "&gt;"; break;
		case '"': rep = "&quot;"; break;
		default: break;
		}
		if(rep != NULL) {
			if(!hc_buf_puts(b, rep)) return false;
		}
		else if(!hc_buf_putc(b, s[i])) {
			return false;
		}
	}
	return true;
}

static bool text_element(hc_buf *out, int x, int y, int size, const char *text)
{
	char head[128];
	(void)snprintf(head, sizeof(head),
		"<text x=\"%d\" y=\"%d\" font-family=\"DejaVu Sans, sans-serif\""
		" font-size=\"%d\">", x, y, size);
	return hc_buf_puts(out, head) && xml_escape(out, text)
		&& hc_buf_puts(out, "</text>\n");
}

/* Split a path into lines of at most ~48 bytes at the " / " separators. */
static bool emit_path_lines(hc_buf *out, const char *path, int y)
{
	char line[LABEL_TEXT];
	size_t start = 0;
	const size_t n = strlen(path);

	for(size_t i = 0; i <= n; i++) {
		const bool end = (i == n);
		const bool brk = (i + 3u <= n && path[i] == ' ' && path[i + 1u] == '/'
			&& path[i + 2u] == ' ') && (i - start >= 40u);
		if(!end && !brk) {
			continue;
		}
		const size_t len = i - start;
		if(len + 1u > sizeof(line)) {
			return false;
		}
		memcpy(line, path + start, len);
		line[len] = '\0';
		if(!text_element(out, 16, y, 13, line)) {
			return false;
		}
		y += 16;
		start = brk ? i + 3u : i + 1u;
		if(brk) i += 2u;
	}
	return true;
}

bool hc_label_location_svg(hc_store *s, const char *location_id,
	const char *lang, bool include_name, hc_buf *out, char *err,
	size_t errsz)
{
	char lcode[LABEL_MAX_DEPTH][32], lids[LABEL_MAX_DEPTH][HC_ID_TEXT];
	size_t depth = 0;
	char cur[HC_ID_TEXT];
	char language[16];
	char path[LABEL_TEXT * 2];
	char name[LABEL_TEXT];
	size_t path_used = 0;
	uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
	uint8_t temp[qrcodegen_BUFFER_LEN_MAX];

	assert(s != NULL);
	assert(location_id != NULL);
	assert(out != NULL);
	if(err != NULL && errsz > 0u) {
		err[0] = '\0';
	}
	if(lang != NULL && lang[0] != '\0') {
		if(!hc_valid_lang(lang)) {
			if(err != NULL) {
				(void)snprintf(err, errsz, "the label language is not valid");
			}
			return false;
		}
		(void)copy_text(language, sizeof(language), lang);
	}
	else if(!hc_label_language(s, language)) {
		(void)copy_text(language, sizeof(language), "en");
	}
	if(!hc_valid_uuid7(location_id)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the location id is not a uuid");
		}
		return false;
	}
	(void)copy_text(cur, sizeof(cur), location_id);
	while(cur[0] != '\0') {
		if(depth >= LABEL_MAX_DEPTH) {
			if(err != NULL) {
				(void)snprintf(err, errsz, "the location tree is too deep");
			}
			return false;
		}
		loc_row row;
		const char *args[1] = { cur };
		memset(&row, 0, sizeof(row));
		if(!hc_store_read(s,
			"SELECT code, COALESCE(parent_id, '') FROM location"
			" WHERE id = ?1 AND deleted_at IS NULL",
			args, 1u, loc_row_cb, &row) || !row.live) {
			if(err != NULL) {
				(void)snprintf(err, errsz, "the location is not live");
			}
			return false;
		}
		(void)copy_text(lcode[depth], sizeof(lcode[depth]), row.code);
		(void)copy_text(lids[depth], sizeof(lids[depth]), cur);
		depth++;
		(void)copy_text(cur, sizeof(cur), row.parent);
	}
	path[0] = '\0';
	for(size_t i = depth; i > 0; i--) {
		char seg[LABEL_TEXT];
		if(!location_name(s, lids[i - 1], language, seg, sizeof(seg))) {
			(void)copy_text(seg, sizeof(seg), lcode[i - 1]);
		}
		const size_t len = strlen(seg);
		if(path_used + len + 4u >= sizeof(path)) {
			break;
		}
		if(path_used > 0) {
			memcpy(path + path_used, " / ", 3u);
			path_used += 3u;
		}
		memcpy(path + path_used, seg, len);
		path_used += len;
		path[path_used] = '\0';
	}
	const bool has_name = include_name
		&& location_name(s, location_id, language, name, sizeof(name));
	const char *code = lcode[0];
	if(!qrcodegen_encodeText(location_id, temp, qr, qrcodegen_Ecc_MEDIUM,
		qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
		if(err != NULL) {
			(void)snprintf(err, errsz, "the QR code did not fit");
		}
		return false;
	}
	const int size = qrcodegen_getSize(qr);
	int scale = 150 / (size + 8);
	if(scale < 2) scale = 2;
	const int pixels = (size + 8) * scale;
	const int x0 = 420 - 12 - pixels;
	const int y0 = (222 - pixels) / 2;
	char g[256];
	(void)snprintf(g, sizeof(g),
		"<g transform=\"translate(%d,%d) scale(%d)\" shape-rendering=\"crispEdges\">\n"
		"<rect x=\"0\" y=\"0\" width=\"%d\" height=\"%d\" fill=\"#ffffff\"/>\n"
		"<path fill=\"#000000\" d=\"", x0, y0, scale, size + 8, size + 8);
	out->len = 0;
	if(!hc_buf_puts(out,
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"70mm\" height=\"37mm\""
		" viewBox=\"0 0 420 222\">\n"
		"<rect width=\"420\" height=\"222\" fill=\"#ffffff\"/>\n")
		|| !text_element(out, 16, 58, 40, code)
		|| !emit_path_lines(out, path, 88)
		|| (has_name && !text_element(out, 16, 204, 15, name))
		|| !hc_buf_puts(out, g)) {
		return false;
	}
	for(int y = 0; y < size; y++) {
		for(int x = 0; x < size; x++) {
			if(!qrcodegen_getModule(qr, x, y)) continue;
			char m[48];
			(void)snprintf(m, sizeof(m), "M%d %dh1v1h-1z",
				x + 4, y + 4);
			if(!hc_buf_puts(out, m)) return false;
		}
	}
	if(!hc_buf_puts(out, "\"/>\n</g>\n</svg>\n")) {
		return false;
	}
	return true;
}
