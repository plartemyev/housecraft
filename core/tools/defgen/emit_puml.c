/* emit_puml.c — the physical diagrams, derived from schema.sql (D49).
 *
 * One file per area, written to docs/design/db/<file>.puml with the same
 * notation the hand-written diagrams used: `<<PK>>`, `<<FK>>`, `*` for a
 * mandatory column, crow's-foot edges derived from each foreign key's
 * nullability, table notes and area legends carried over from the
 * '-- hc:' directives. Every edge points from the referenced table to the
 * referencing one, so the notation is uniform where the hand-written files
 * sometimes drew the same fact in either direction.
 */

#include "defgen.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *type_name(d_type_t t)
{
	switch(t) {
	case D_T_TEXT: return "TEXT";
	case D_T_INT: return "INTEGER";
	case D_T_DATE: return "DATE";
	case D_T_JSON: return "JSON";
	case D_T_BOOL: return "BOOLEAN";
	}
	return "?";
}

/* The entity block: columns in declared order, a `--` after the last
 * primary-key column, like the hand-written files. */
static bool emit_entity(hc_buf * out, const d_tab_t * t)
{
	int last_pk = -1;

	assert(out != NULL);
	assert(t != NULL);

	for(int i = 0; i < t->n_cols; i++) {
		if(t->cols[i].pk) {
			last_pk = i;
		}
	}
	if(!hc_buf_puts(out, "entity \"") || !hc_buf_puts(out, t->name)
		|| !hc_buf_puts(out, "\" as ") || !hc_buf_puts(out, t->name)
		|| !hc_buf_puts(out, " {\n")) {
		return false;
	}
	for(int i = 0; i < t->n_cols; i++) {
		const d_col_t *c = &t->cols[i];
		if(!hc_buf_puts(out, "  ")) {
			return false;
		}
		if(c->not_null && !hc_buf_putc(out, '*')) {
			return false;
		}
		if(!hc_buf_putc(out, ' ') || !hc_buf_puts(out, c->name)
			|| !hc_buf_puts(out, " : ")
			|| !hc_buf_puts(out, type_name(c->type))) {
			return false;
		}
		if(c->pk && !hc_buf_puts(out, " <<PK>>")) {
			return false;
		}
		if(c->fk && !hc_buf_puts(out, " <<FK>>")) {
			return false;
		}
		if(!hc_buf_putc(out, '\n')) {
			return false;
		}
		if(c->pk && i == last_pk && last_pk < t->n_cols - 1
			&& !hc_buf_puts(out, "  --\n")) {
			return false;
		}
	}
	return hc_buf_puts(out, "}\n");
}

static bool emit_relations(hc_buf * out, const d_tab_t * t)
{
	assert(out != NULL);
	assert(ctx != NULL);
	assert(t != NULL);

	for(int i = 0; i < t->n_cols; i++) {
		const d_col_t *c = &t->cols[i];
		if(!c->fk) {
			continue;
		}
		if(!hc_buf_puts(out, c->fk_table)
			|| !hc_buf_puts(out, c->not_null ? " ||--o{ " : " |o--o{ ")
			|| !hc_buf_puts(out, t->name)) {
			return false;
		}
		if(c->label[0] != '\0' && (!hc_buf_puts(out, " : \"")
			|| !hc_buf_puts(out, c->label) || !hc_buf_putc(out, '"'))) {
			return false;
		}
		if(!hc_buf_putc(out, '\n')) {
			return false;
		}
	}
	return true;
}

static bool emit_table_note(hc_buf * out, const d_tab_t * t)
{
	assert(out != NULL);
	assert(t != NULL);

	if(t->n_note == 0) {
		return true;
	}
	if(!hc_buf_puts(out, "note bottom of ") || !hc_buf_puts(out, t->name)
		|| !hc_buf_putc(out, '\n')) {
		return false;
	}
	for(int i = 0; i < t->n_note; i++) {
		if(!hc_buf_puts(out, "  ") || !hc_buf_puts(out, t->note[i])
			|| !hc_buf_putc(out, '\n')) {
			return false;
		}
	}
	return hc_buf_puts(out, "end note\n");
}

static bool emit_area(hc_buf * out, const d_ctx_t * ctx,
	const d_area_t * a)
{
	assert(out != NULL);
	assert(ctx != NULL);
	assert(a != NULL);

	if(!hc_buf_puts(out, "' Generated from core/schema.sql by defgen (D49)")
		|| !hc_buf_puts(out, " — do not edit.\n")
		|| !hc_buf_puts(out, "@startuml\ntitle ")
		|| !hc_buf_puts(out, a->title)
		|| !hc_buf_puts(out, "\nhide circle\nskinparam linetype ortho\n")
		|| !hc_buf_puts(out, "skinparam shadowing false\n\n")) {
		return false;
	}
	bool first_entity = true;
	for(int i = 0; i < ctx->n_tables; i++) {
		const d_tab_t *t = &ctx->tables[i];
		if(t->area != (int)(a - ctx->areas)) {
			continue;
		}
		if(!first_entity && !hc_buf_putc(out, '\n')) {
			return false;
		}
		first_entity = false;
		if(!emit_entity(out, t)) {
			return false;
		}
	}
	if(!hc_buf_putc(out, '\n')) {
		return false;
	}
	for(int i = 0; i < ctx->n_tables; i++) {
		const d_tab_t *t = &ctx->tables[i];
		if(t->area != (int)(a - ctx->areas)) {
			continue;
		}
		if(!emit_relations(out, t)) {
			return false;
		}
	}
	for(int i = 0; i < ctx->n_tables; i++) {
		const d_tab_t *t = &ctx->tables[i];
		if(t->area != (int)(a - ctx->areas)) {
			continue;
		}
		if(!emit_table_note(out, t)) {
			return false;
		}
	}
	if(a->n_note > 0) {
		if(!hc_buf_puts(out, "\nlegend right\n")) {
			return false;
		}
		for(int i = 0; i < a->n_note; i++) {
			if(!hc_buf_putc(out, ' ') || !hc_buf_puts(out, a->note[i])
				|| !hc_buf_putc(out, '\n')) {
				return false;
			}
		}
		if(!hc_buf_puts(out, "endlegend\n")) {
			return false;
		}
	}
	return hc_buf_puts(out, "@enduml\n");
}

bool dpuml_emit(d_ctx_t * ctx, const char *dir)
{
	char err[D_MAX_ERR];

	assert(ctx != NULL);
	assert(dir != NULL);

	for(int i = 0; i < ctx->n_areas; i++) {
		const d_area_t *a = &ctx->areas[i];
		hc_buf out;
		char path[512];

		if(!hc_buf_init(&out, 8u * 1024u)) {
			snprintf(err, sizeof(err), "out of memory");
			goto fail;
		}
		if(!emit_area(&out, ctx, a)) {
			hc_buf_free(&out);
			snprintf(err, sizeof(err), "out of memory");
			goto fail;
		}
		snprintf(path, sizeof(path), "%s/%s.puml", dir, a->file);
		if(!d_write_file(path, out.data, out.len, err, sizeof(err))) {
			hc_buf_free(&out);
			goto fail;
		}
		hc_buf_free(&out);
	}
	return true;

fail:
	snprintf(ctx->err, sizeof(ctx->err), "%s", err);
	return false;
}
