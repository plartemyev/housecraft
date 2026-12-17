/* sql.c — the strict parser of core/schema.sql.
 *
 * The dialect is documented in the header of schema.sql: CREATE TABLE and
 * CREATE INDEX only, five column types, NOT NULL / PRIMARY KEY / REFERENCES
 * on columns, table-level PRIMARY KEY and FOREIGN KEY, and the '-- hc:'
 * directives that carry the diagram metadata (areas, titles, legends,
 * relation labels). Anything else is an error that names the line and the
 * column — the generator refuses to guess (one definition, D49).
 *
 * The parser walks with a tokenizer and a two-token lookahead; there is no
 * recursion and every cap is fixed (Power of Ten rules 1–2).
 */

#include "defgen.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define D_MAX_PENDING 64

static char c_namebuf[D_NAMESZ]; /* scratch: the column name being defined */

static d_tab_t *find_table(d_ctx_t * ctx, const char *name);
static d_col_t *find_col(d_tab_t * t, const char *name);

typedef enum { TK_END, TK_IDENT, TK_PUNCT } d_tokkind_t;

typedef struct {
	d_tokkind_t kind;
	char text[D_NAMESZ]; /* ident; quoted identifiers arrive unquoted */
	char punct;
	size_t pos; /* offset of the token's first byte */
} d_tok_t;

typedef struct {
	const char *t;
	size_t n;
	size_t pos;
	const char *path;
	d_ctx_t *ctx;
	/* deferred '-- hc: tnote' and '-- hc: rel' lines, resolved at the end */
	struct {
		char table[D_NAMESZ];
		char col[D_NAMESZ]; /* empty for tnote */
		char *text;         /* arena-owned */
	} pending[D_MAX_PENDING];
	int n_pending;
} d_parser_t;

/* ─────────────────────────── diagnostics ─────────────────────────── */

static void perr(d_parser_t * p, size_t pos, const char *msg)
{
	size_t line = 1, col = 1, i;

	assert(p != NULL);
	assert(msg != NULL);

	for(i = 0; i < pos && i < p->n; i++) {
		if(p->t[i] == '\n') {
			line++;
			col = 1;
		} else {
			col++;
		}
	}
	snprintf(p->ctx->err, sizeof(p->ctx->err), "%s:%zu:%zu: %s", p->path,
		line, col, msg);
}

static void oom(d_parser_t * p, size_t pos)
{
	perr(p, pos, "out of arena");
}

/* ─────────────────────────── directives ─────────────────────────── */

/* True when only whitespace separates `pos` from the previous newline (or
 * the start of the file). */
static bool at_line_start(const d_parser_t * p, size_t pos)
{
	size_t i;

	for(i = pos; i > 0; i--) {
		char c = p->t[i - 1u];
		if(c == '\n') {
			return true;
		}
		if(c != ' ' && c != '\t' && c != '\r') {
			return false;
		}
	}
	return true;
}

/* Read the rest of the line into buf, trimmed. */
static void rest_of_line(const d_parser_t * p, size_t pos, char *buf,
	size_t size)
{
	size_t end = pos, len = 0;

	while(end < p->n && p->t[end] != '\n') {
		end++;
	}
	while(pos < end && len + 1u < size
		&& (p->t[pos] == ' ' || p->t[pos] == '\t' || p->t[pos] == '\r')) {
		pos++;
	}
	while(end > pos && (p->t[end - 1u] == ' ' || p->t[end - 1u] == '\t'
		|| p->t[end - 1u] == '\r')) {
		end--;
	}
	while(pos < end && len + 1u < size) {
		buf[len++] = p->t[pos++];
	}
	buf[len] = '\0';
}

static int find_area(d_ctx_t * ctx, const char *name)
{
	int i;

	for(i = 0; i < ctx->n_areas; i++) {
		if(strcmp(ctx->areas[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

/* '-- hc: area <name> [file]' — the file basename names the diagram the
 * area is written to. */
static bool dir_area(d_parser_t * p, size_t pos)
{
	char line[D_TEXTSZ];
	char name[D_NAMESZ], file[D_NAMESZ];
	int i;

	rest_of_line(p, pos, line, sizeof(line));
	i = find_area(p->ctx, line); /* single-token form first */
	if(i >= 0) {
		p->ctx->cur_area = i;
		return true;
	}
	if(sscanf(line, "%63s %63s", name, file) == 2) {
		i = find_area(p->ctx, name);
		if(i >= 0) {
			p->ctx->cur_area = i;
			return true;
		}
		if(p->ctx->n_areas >= D_MAX_AREAS) {
			perr(p, pos, "too many '-- hc: area' directives");
			return false;
		}
		/* The name is an identifier; the file basename may start with
		 * its ordering number, so lowercase letters, digits and
		 * hyphens are allowed there. */
		bool file_ok = file[0] != '\0';
		for(size_t k = 0; file_ok && file[k] != '\0'; k++) {
			char ch = file[k];
			if(!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')
				|| ch == '-')) {
				file_ok = false;
			}
		}
		if(!d_is_ident(name) || !file_ok) {
			perr(p, pos,
				"'-- hc: area' wants an area name and a file basename");
			return false;
		}
		d_area_t *a = &p->ctx->areas[p->ctx->n_areas++];
		memset(a, 0, sizeof(*a));
		snprintf(a->name, sizeof(a->name), "%s", name);
		snprintf(a->file, sizeof(a->file), "%s", file);
		p->ctx->cur_area = p->ctx->n_areas - 1;
		return true;
	}
	perr(p, pos,
		"'-- hc: area' wants '<name> <file-basename>' or a known area name");
	return false;
}

static bool dir_areatitle(d_parser_t * p, size_t pos)
{
	d_area_t *a;

	if(p->ctx->cur_area < 0) {
		perr(p, pos, "'-- hc: areatitle' before any area");
		return false;
	}
	a = &p->ctx->areas[p->ctx->cur_area];
	rest_of_line(p, pos, a->title, sizeof(a->title));
	return true;
}

static bool dir_note(d_parser_t * p, size_t pos)
{
	d_area_t *a;
	char line[D_TEXTSZ];

	if(p->ctx->cur_area < 0) {
		perr(p, pos, "'-- hc: note' before any area");
		return false;
	}
	a = &p->ctx->areas[p->ctx->cur_area];
	if(a->n_note >= D_MAX_NOTES) {
		perr(p, pos, "too many note lines in one area");
		return false;
	}
	line[0] = '\0';
	rest_of_line(p, pos, line, sizeof(line));
	a->note[a->n_note] = hc_arena_strdup(&p->ctx->arena, line,
		strlen(line));
	if(a->note[a->n_note] == NULL) {
		oom(p, pos);
		return false;
	}
	a->n_note++;
	return true;
}

static bool dir_tnote(d_parser_t * p, size_t pos, const char *table)
{
	char line[D_TEXTSZ];

	if(p->n_pending >= D_MAX_PENDING) {
		perr(p, pos, "too many deferred '-- hc:' directives");
		return false;
	}
	line[0] = '\0';
	rest_of_line(p, pos, line, sizeof(line));
	char *copy = hc_arena_strdup(&p->ctx->arena, line, strlen(line));
	if(copy == NULL) {
		oom(p, pos);
		return false;
	}
	snprintf(p->pending[p->n_pending].table, D_NAMESZ, "%s", table);
	p->pending[p->n_pending].col[0] = '\0';
	p->pending[p->n_pending].text = copy;
	p->n_pending++;
	return true;
}

/* '-- hc: rel table.col "label"' — a label for the diagram edge of a
 * foreign key. */
static bool dir_rel(d_parser_t * p, size_t pos)
{
	char line[D_TEXTSZ];
	char ref[D_NAMESZ * 2], label[D_NAMESZ];
	char table[D_NAMESZ], col[D_NAMESZ];

	rest_of_line(p, pos, line, sizeof(line));
	if(sscanf(line, "%127s \"%63[^\"]\"", ref, label) != 2) {
		perr(p, pos, "'-- hc: rel' wants 'table.column \"label\"'");
		return false;
	}
	char *dot = strchr(ref, '.');
	if(dot == NULL || dot == ref) {
		perr(p, pos, "'-- hc: rel' wants 'table.column \"label\"'");
		return false;
	}
	size_t tlen = (size_t)(dot - ref);
	char tbuf[D_NAMESZ];
	if(tlen >= D_NAMESZ || !d_is_ident(dot + 1u)) {
		perr(p, pos, "'-- hc: rel' wants 'table.column \"label\"'");
		return false;
	}
	snprintf(tbuf, sizeof(tbuf), "%.*s", (int)tlen, ref);
	if(!d_is_ident(tbuf)) {
		perr(p, pos, "'-- hc: rel' wants 'table.column \"label\"'");
		return false;
	}
	snprintf(table, D_NAMESZ, "%.*s", (int)(dot - ref), ref);
	snprintf(col, D_NAMESZ, "%s", dot + 1u);

	if(p->n_pending >= D_MAX_PENDING) {
		perr(p, pos, "too many deferred '-- hc:' directives");
		return false;
	}
	snprintf(p->pending[p->n_pending].table, D_NAMESZ, "%s", table);
	snprintf(p->pending[p->n_pending].col, D_NAMESZ, "%s", col);
	char *copy = hc_arena_strdup(&p->ctx->arena, label, strlen(label));
	if(copy == NULL) {
		oom(p, pos);
		return false;
	}
	p->pending[p->n_pending].text = copy;
	p->n_pending++;
	return true;
}

/* Consume a whole '--' comment; process it when it is a line-start
 * '-- hc:' directive. */
static bool skip_comment(d_parser_t * p, size_t pos, size_t * end)
{
	bool directive = at_line_start(p, pos) && pos + 6u <= p->n
		&& strncmp(p->t + pos, "-- hc:", 6u) == 0;
	size_t body = pos + 6u; /* past "-- hc:" */

	while(*end < p->n && p->t[*end] != '\n') {
		(*end)++;
	}
	if(!directive) {
		return true;
	}
	/* Skip the directive word. */
	size_t word = body;
	while(word < *end && p->t[word] == ' ') {
		word++;
	}
	size_t wend = word;
	while(wend < *end && p->t[wend] != ' ' && p->t[wend] != '\r') {
		wend++;
	}
	size_t wlen = wend - word;
	if(wlen == 4u && memcmp(p->t + word, "area", 4u) == 0) {
		return dir_area(p, wend);
	}
	if(wlen == 9u && memcmp(p->t + word, "areatitle", 9u) == 0) {
		return dir_areatitle(p, wend);
	}
	if(wlen == 4u && memcmp(p->t + word, "note", 4u) == 0) {
		return dir_note(p, wend);
	}
	if(wlen == 5u && memcmp(p->t + word, "tnote", 5u) == 0) {
		char table[D_NAMESZ];
		size_t ts = wend;
		while(ts < *end && p->t[ts] == ' ') {
			ts++;
		}
		size_t te = ts;
		while(te < *end && p->t[te] != ' ' && p->t[te] != '\r') {
			te++;
		}
		if(te == ts || te - ts >= D_NAMESZ) {
			perr(p, ts, "'-- hc: tnote' wants a table name");
			return false;
		}
		snprintf(table, D_NAMESZ, "%.*s", (int)(te - ts), p->t + ts);
		return dir_tnote(p, te, table);
	}
	if(wlen == 3u && memcmp(p->t + word, "rel", 3u) == 0) {
		return dir_rel(p, wend);
	}
	perr(p, word, "unknown '-- hc:' directive");
	return false;
}

/* ─────────────────────────── tokenizer ─────────────────────────── */

static bool tok_next(d_parser_t * p, d_tok_t * tok)
{
	for(;;) {
		while(p->pos < p->n && (p->t[p->pos] == ' '
			|| p->t[p->pos] == '\t' || p->t[p->pos] == '\r'
			|| p->t[p->pos] == '\n')) {
			p->pos++;
		}
		if(p->pos + 1u < p->n && p->t[p->pos] == '-'
			&& p->t[p->pos + 1u] == '-') {
			size_t end = p->pos;
			if(!skip_comment(p, p->pos, &end)) {
				return false;
			}
			p->pos = end;
			continue;
		}
		break;
	}
	tok->pos = p->pos;
	if(p->pos >= p->n) {
		tok->kind = TK_END;
		return true;
	}
	char c = p->t[p->pos];
	if(c == '(' || c == ')' || c == ',' || c == ';') {
		tok->kind = TK_PUNCT;
		tok->punct = c;
		p->pos++;
		return true;
	}
	if(c == '"') {
		size_t end = p->pos + 1u;
		while(end < p->n && p->t[end] != '"') {
			end++;
		}
		if(end >= p->n || end - p->pos >= D_NAMESZ) {
			perr(p, p->pos, "unterminated or oversized quoted identifier");
			return false;
		}
		tok->kind = TK_IDENT;
		snprintf(tok->text, D_NAMESZ, "%.*s", (int)(end - p->pos - 1u),
			p->t + p->pos + 1u);
		p->pos = end + 1u;
		return true;
	}
	if(isalpha((unsigned char)c) || c == '_') {
		size_t end = p->pos;
		while(end < p->n && (isalnum((unsigned char)p->t[end])
			|| p->t[end] == '_')) {
			end++;
		}
		if(end - p->pos >= D_NAMESZ) {
			perr(p, p->pos, "identifier too long");
			return false;
		}
		tok->kind = TK_IDENT;
		snprintf(tok->text, D_NAMESZ, "%.*s", (int)(end - p->pos),
			p->t + p->pos);
		p->pos = end;
		return true;
	}
	perr(p, p->pos, "unexpected character");
	return false;
}

/* ─────────────────────────── table parsing ─────────────────────────── */

static bool parse_type(d_parser_t * p, const d_tok_t * tok, d_type_t * out)
{
	static const struct {
		const char *name;
		d_type_t type;
	} known[] = {
		{"TEXT", D_T_TEXT}, {"INTEGER", D_T_INT}, {"DATE", D_T_DATE},
		{"JSON", D_T_JSON}, {"BOOLEAN", D_T_BOOL},
	};
	for(size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if(strcmp(tok->text, known[i].name) == 0) {
			*out = known[i].type;
			return true;
		}
	}
	perr(p, tok->pos, "unknown column type (want TEXT, INTEGER, DATE, JSON or BOOLEAN)");
	return false;
}

static d_tab_t *add_table(d_parser_t * p, const char *name, size_t pos)
{
	d_tab_t *t;

	if(p->ctx->n_tables >= D_MAX_TABLES) {
		perr(p, pos, "too many tables");
		return NULL;
	}
	for(int i = 0; i < p->ctx->n_tables; i++) {
		if(strcmp(p->ctx->tables[i].name, name) == 0) {
			perr(p, pos, "duplicate table name");
			return NULL;
		}
	}
	if(p->ctx->cur_area < 0) {
		perr(p, pos, "table outside any '-- hc: area'");
		return NULL;
	}
	if(!d_is_ident(name)) {
		perr(p, pos, "table name is not a lowercase identifier");
		return NULL;
	}
	t = &p->ctx->tables[p->ctx->n_tables++];
	memset(t, 0, sizeof(*t));
	snprintf(t->name, sizeof(t->name), "%s", name);
	t->area = p->ctx->cur_area;
	return t;
}

static d_col_t *add_col(d_parser_t * p, d_tab_t * t, const char *name,
	size_t pos, d_type_t type)
{
	d_col_t *c;

	if(t->n_cols >= D_MAX_COLS) {
		perr(p, pos, "too many columns in one table");
		return NULL;
	}
	for(int i = 0; i < t->n_cols; i++) {
		if(strcmp(t->cols[i].name, name) == 0) {
			perr(p, pos, "duplicate column name");
			return NULL;
		}
	}
	c = &t->cols[t->n_cols++];
	memset(c, 0, sizeof(*c));
	snprintf(c->name, sizeof(c->name), "%s", name);
	c->type = type;
	return c;
}

/* Parse a column definition: name type [NOT NULL] [PRIMARY KEY]
 * [REFERENCES t(c)]; the name token is already consumed. The constraint
 * loop ends on ',' or on ')' (which is un-consumed). */
static bool parse_column_def(d_parser_t * p, d_tab_t * t, const d_tok_t * name_tok)
{
	d_tok_t tok;
	d_type_t type;
	d_col_t *c;

	snprintf(c_namebuf, sizeof(c_namebuf), "%s", name_tok->text);
	if(!tok_next(p, &tok) || tok.kind != TK_IDENT) {
		perr(p, tok.pos, "expected a column type");
		return false;
	}
	if(!parse_type(p, &tok, &type)) {
		return false;
	}
	c = add_col(p, t, c_namebuf, name_tok->pos, type);
	if(c == NULL) {
		return false;
	}
	for(;;) {
		if(!tok_next(p, &tok)) {
			return false;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ',') {
			return true;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ')') {
			p->pos = tok.pos; /* un-consumed for the outer loop */
			return true;
		}
		if(tok.kind != TK_IDENT) {
			perr(p, tok.pos,
				"expected NOT NULL, PRIMARY KEY, REFERENCES, ',' or ')'");
			return false;
		}
		if(strcmp(tok.text, "NOT") == 0) {
			if(!tok_next(p, &tok) || strcmp(tok.text, "NULL") != 0) {
				perr(p, tok.pos, "expected NULL after NOT");
				return false;
			}
			c->not_null = true;
			continue;
		}
		if(strcmp(tok.text, "PRIMARY") == 0) {
			if(!tok_next(p, &tok) || strcmp(tok.text, "KEY") != 0) {
				perr(p, tok.pos, "expected KEY after PRIMARY");
				return false;
			}
			c->pk = true;
			c->not_null = true;
			continue;
		}
		if(strcmp(tok.text, "REFERENCES") == 0) {
			d_tok_t ref;
			if(!tok_next(p, &ref) || ref.kind != TK_IDENT) {
				perr(p, tok.pos, "expected a table name after REFERENCES");
				return false;
			}
			if(!tok_next(p, &tok) || tok.punct != '(') {
				perr(p, tok.pos, "expected '(' after REFERENCES table");
				return false;
			}
			if(!tok_next(p, &tok) || tok.kind != TK_IDENT) {
				perr(p, tok.pos, "expected a column name in REFERENCES");
				return false;
			}
			snprintf(c->fk_table, D_NAMESZ, "%s", ref.text);
			snprintf(c->fk_col, D_NAMESZ, "%s", tok.text);
			c->fk = true;
			if(!tok_next(p, &tok) || tok.punct != ')') {
				perr(p, tok.pos, "expected ')' closing REFERENCES");
				return false;
			}
			continue;
		}
		perr(p, tok.pos, "unsupported column constraint");
		return false;
	}
}

/* Parse a table-level constraint: PRIMARY KEY (cols) or FOREIGN KEY (col)
 * REFERENCES t(c). The keyword token is already consumed. */
static bool parse_table_constraint(d_parser_t * p, d_tab_t * t,
	const char * keyword)
{
	d_tok_t tok;
	d_col_t *c = NULL;
	bool is_pk = strcmp(keyword, "PRIMARY") == 0;

	if(!tok_next(p, &tok) || strcmp(tok.text, "KEY") != 0) {
		perr(p, tok.pos, "expected KEY");
		return false;
	}
	if(!tok_next(p, &tok) || tok.punct != '(') {
		perr(p, tok.pos, "expected '(' after the key");
		return false;
	}
	for(;;) {
		if(!tok_next(p, &tok)) {
			return false;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ')') {
			break;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ',') {
			continue;
		}
		if(tok.kind != TK_IDENT) {
			perr(p, tok.pos, "expected a column name in the key");
			return false;
		}
		if(!is_pk && c != NULL) {
			perr(p, tok.pos,
				"a FOREIGN KEY names exactly one column");
			return false;
		}
		c = find_col(t, tok.text);
		if(c == NULL) {
			perr(p, tok.pos, "the key names an unknown column");
			return false;
		}
		if(is_pk) {
			c->pk = true;
			c->not_null = true;
		}
	}
	if(c == NULL) {
		perr(p, tok.pos, "the key names no column");
		return false;
	}
	if(is_pk) {
		return true;
	}
	if(!tok_next(p, &tok) || strcmp(tok.text, "REFERENCES") != 0) {
		perr(p, tok.pos, "expected REFERENCES after FOREIGN KEY");
		return false;
	}
	d_tok_t ref;
	if(!tok_next(p, &ref) || ref.kind != TK_IDENT) {
		perr(p, tok.pos, "expected a table name after REFERENCES");
		return false;
	}
	if(!tok_next(p, &tok) || tok.punct != '(') {
		perr(p, tok.pos, "expected '(' after REFERENCES table");
		return false;
	}
	if(!tok_next(p, &tok) || tok.kind != TK_IDENT) {
		perr(p, tok.pos, "expected a column name in REFERENCES");
		return false;
	}
	snprintf(c->fk_table, D_NAMESZ, "%s", ref.text);
	snprintf(c->fk_col, D_NAMESZ, "%s", tok.text);
	c->fk = true;
	if(!tok_next(p, &tok) || tok.punct != ')') {
		perr(p, tok.pos, "expected ')' closing REFERENCES");
		return false;
	}
	return true;
}

/* Parse `CREATE TABLE name ( items ) ;` where an item is a column
 * definition or a table-level PRIMARY KEY / FOREIGN KEY constraint. */
static bool parse_create_table(d_parser_t * p, const d_tok_t * name_tok)
{
	d_tok_t tok;
	d_tab_t *t = add_table(p, name_tok->text, name_tok->pos);
	if(t == NULL) {
		return false;
	}
	for(;;) {
		if(!tok_next(p, &tok)) {
			return false;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ')') {
			break;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ',') {
			continue;
		}
		if(tok.kind != TK_IDENT) {
			perr(p, tok.pos,
				"expected a column definition or a table constraint");
			return false;
		}
		if(strcmp(tok.text, "PRIMARY") == 0
			|| strcmp(tok.text, "FOREIGN") == 0) {
			if(!parse_table_constraint(p, t, tok.text)) {
				return false;
			}
			continue;
		}
		if(!parse_column_def(p, t, &tok)) {
			return false;
		}
	}
	if(!tok_next(p, &tok) || tok.kind != TK_PUNCT || tok.punct != ';') {
		perr(p, tok.pos, "expected ';' after CREATE TABLE");
		return false;
	}
	return true;
}

/* Parse `CREATE [UNIQUE] INDEX name ON tbl ( cols ) ;`. */
static bool parse_create_index(d_parser_t * p, const d_tok_t * first,
	bool unique)
{
	d_tok_t tok;
	d_index_t *idx;

	if(p->ctx->n_indexes >= D_MAX_INDEXES) {
		perr(p, first->pos, "too many indexes");
		return false;
	}
	idx = &p->ctx->indexes[p->ctx->n_indexes];
	memset(idx, 0, sizeof(*idx));
	idx->unique = unique;

	if(!tok_next(p, &tok) || tok.kind != TK_IDENT) {
		perr(p, tok.pos, "expected the index name");
		return false;
	}
	snprintf(idx->name, sizeof(idx->name), "%s", tok.text);
	if(!tok_next(p, &tok) || strcmp(tok.text, "ON") != 0) {
		perr(p, tok.pos, "expected ON in CREATE INDEX");
		return false;
	}
	if(!tok_next(p, &tok) || tok.kind != TK_IDENT) {
		perr(p, tok.pos, "expected the table name");
		return false;
	}
	snprintf(idx->table, sizeof(idx->table), "%s", tok.text);
	if(!tok_next(p, &tok) || tok.punct != '(') {
		perr(p, tok.pos, "expected '(' before the index columns");
		return false;
	}
	for(;;) {
		if(!tok_next(p, &tok)) {
			return false;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ')') {
			break;
		}
		if(tok.kind == TK_PUNCT && tok.punct == ',') {
			continue;
		}
		if(tok.kind != TK_IDENT) {
			perr(p, tok.pos, "expected a column name in the index");
			return false;
		}
		if(idx->n_cols >= D_MAX_INDEX_COLS) {
			perr(p, tok.pos, "too many columns in one index");
			return false;
		}
		snprintf(idx->cols[idx->n_cols++], D_NAMESZ, "%s", tok.text);
	}
	if(idx->n_cols == 0) {
		perr(p, tok.pos, "an index needs at least one column");
		return false;
	}
	if(!tok_next(p, &tok) || tok.kind != TK_PUNCT || tok.punct != ';') {
		perr(p, tok.pos, "expected ';' after CREATE INDEX");
		return false;
	}
	p->ctx->n_indexes++;
	return true;
}

/* ─────────────────────────── deferred directives ─────────────────────────── */

static d_tab_t *find_table(d_ctx_t * ctx, const char *name)
{
	for(int i = 0; i < ctx->n_tables; i++) {
		if(strcmp(ctx->tables[i].name, name) == 0) {
			return &ctx->tables[i];
		}
	}
	return NULL;
}

static d_col_t *find_col(d_tab_t * t, const char *name)
{
	for(int i = 0; i < t->n_cols; i++) {
		if(strcmp(t->cols[i].name, name) == 0) {
			return &t->cols[i];
		}
	}
	return NULL;
}

static bool resolve_pending(d_parser_t * p)
{
	for(int i = 0; i < p->n_pending; i++) {
		d_tab_t *t = find_table(p->ctx, p->pending[i].table);
		if(t == NULL) {
			snprintf(p->ctx->err, sizeof(p->ctx->err),
				"a '-- hc:' directive names unknown table %s",
				p->pending[i].table);
			return false;
		}
		if(p->pending[i].col[0] == '\0') {
			if(t->n_note >= D_MAX_NOTES) {
				snprintf(p->ctx->err, sizeof(p->ctx->err),
					"too many note lines on table %s", t->name);
				return false;
			}
			t->note[t->n_note++] = p->pending[i].text;
			continue;
		}
		d_col_t *c = find_col(t, p->pending[i].col);
		if(c == NULL) {
			snprintf(p->ctx->err, sizeof(p->ctx->err),
				"'-- hc: rel' names unknown column %s.%s",
				t->name, p->pending[i].col);
			return false;
		}
		snprintf(c->label, sizeof(c->label), "%s", p->pending[i].text);
	}
	return true;
}

/* ─────────────────────────── entry points ─────────────────────────── */

bool dsql_parse_file(d_ctx_t * ctx, const char *path)
{
	d_parser_t p;
	d_tok_t tok;
	char *text;
	size_t len;
	bool ok = true;

	assert(ctx != NULL);
	assert(path != NULL);

	text = d_read_file(path, &len, ctx->err, sizeof(ctx->err));
	if(text == NULL) {
		return false;
	}
	memset(&p, 0, sizeof(p));
	p.t = text;
	p.n = len;
	p.path = path;
	p.ctx = ctx;
	ctx->cur_area = -1;

	while(ok) {
		if(!tok_next(&p, &tok)) {
			ok = false;
			break;
		}
		if(tok.kind == TK_END) {
			break;
		}
		if(tok.kind != TK_IDENT || strcmp(tok.text, "CREATE") != 0) {
			perr(&p, tok.pos, "expected CREATE");
			ok = false;
			break;
		}
		if(!tok_next(&p, &tok)) {
			ok = false;
			break;
		}
		if(tok.kind == TK_IDENT && strcmp(tok.text, "TABLE") == 0) {
			d_tok_t name_tok = { TK_END, { 0 }, 0, 0 };
			if(!tok_next(&p, &name_tok) || name_tok.kind != TK_IDENT) {
				perr(&p, name_tok.pos, "expected the table name");
				ok = false;
				break;
			}
			if(!tok_next(&p, &tok) || tok.punct != '(') {
				perr(&p, tok.pos, "expected '(' after the table name");
				ok = false;
				break;
			}
			if(!parse_create_table(&p, &name_tok)) {
				ok = false;
				break;
			}
			continue;
		}
		if(tok.kind == TK_IDENT && strcmp(tok.text, "UNIQUE") == 0) {
			if(!tok_next(&p, &tok) || strcmp(tok.text, "INDEX") != 0) {
				perr(&p, tok.pos, "expected INDEX after UNIQUE");
				ok = false;
				break;
			}
			if(!parse_create_index(&p, &tok, true)) {
				ok = false;
			}
			continue;
		}
		if(tok.kind == TK_IDENT && strcmp(tok.text, "INDEX") == 0) {
			if(!parse_create_index(&p, &tok, false)) {
				ok = false;
			}
			continue;
		}
		perr(&p, tok.pos, "expected TABLE, INDEX or UNIQUE INDEX after CREATE");
		ok = false;
	}

	if(ok && !resolve_pending(&p)) {
		ok = false;
	}
	free(text);
	return ok;
}

bool dsql_check(d_ctx_t * ctx)
{
	assert(ctx != NULL);

	for(int i = 0; i < ctx->n_tables; i++) {
		d_tab_t *t = &ctx->tables[i];
		int npk = 0;
		for(int j = 0; j < t->n_cols; j++) {
			if(t->cols[j].pk) {
				npk++;
			}
			if(!t->cols[j].fk) {
				continue;
			}
			d_tab_t *r = find_table(ctx, t->cols[j].fk_table);
			if(r == NULL) {
				snprintf(ctx->err, sizeof(ctx->err),
					"table %s: foreign key to unknown table %s",
					t->name, t->cols[j].fk_table);
				return false;
			}
			if(find_col(r, t->cols[j].fk_col) == NULL) {
				snprintf(ctx->err, sizeof(ctx->err),
					"table %s: foreign key to unknown column %s.%s",
					t->name, t->cols[j].fk_table,
					t->cols[j].fk_col);
				return false;
			}
		}
		if(npk == 0) {
			snprintf(ctx->err, sizeof(ctx->err),
				"table %s has no primary key", t->name);
			return false;
		}
	}
	for(int i = 0; i < ctx->n_indexes; i++) {
		d_index_t *idx = &ctx->indexes[i];
		d_tab_t *t = find_table(ctx, idx->table);
		if(t == NULL) {
			snprintf(ctx->err, sizeof(ctx->err),
				"index %s on unknown table %s", idx->name,
				idx->table);
			return false;
		}
		for(int j = 0; j < idx->n_cols; j++) {
			if(find_col(t, idx->cols[j]) == NULL) {
				snprintf(ctx->err, sizeof(ctx->err),
					"index %s names unknown column %s.%s",
					idx->name, idx->table, idx->cols[j]);
				return false;
			}
		}
	}
	ctx->err[0] = '\0';
	return true;
}
