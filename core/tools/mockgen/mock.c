/* mock.c — the engine of the generator: the seeded source, the ids and
 * the dates, the envelope every event leaves in, and the set-up block as a
 * proposal (mock.h). The rules of the story are in mock_life.c. */

#include "mock.h"
#include "mock_data.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "hc_events.h"
#include "hc_sync.h"

#define MOCK_START_MS 1767657600000ull /* a Monday, 08:00 */
#define MOCK_CHECK_MARGIN 4096u
#define MOCK_TEXT 2048u

static const hc_mock_rules rules[HC_MOCK_PROFILES] = {
	[HC_MOCK_TINY] = { "tiny", 1, 4, 1, 5, false },
	[HC_MOCK_WEEK] = { "week", 1, 1000, 1, 5, false },
	[HC_MOCK_YEAR] = { "year", 52, 1000, 2, 5, false },
	[HC_MOCK_TEN_YEAR] = { "ten-year", 520, 1000, 2, 5, false },
	[HC_MOCK_MERGE] = { "merge", 4, 12, 2, 5, true },
};

/* ─────────────────────────── the source ─────────────────────────── */

/* splitmix64: small, explicit, the same on every platform (14 §2). */
static uint64_t next(hc_mock_t *m)
{
	uint64_t z = (m->s += 0x9e3779b97f4a7c15ull);

	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	return z ^ (z >> 31);
}

uint32_t hc_mock_below(hc_mock_t *m, uint32_t n)
{
	return (n == 0) ? 0u : (uint32_t)(next(m) % n);
}

bool hc_mock_chance(hc_mock_t *m, uint32_t pct)
{
	return hc_mock_below(m, 100u) < pct;
}

long long hc_mock_between(hc_mock_t *m, long long low, long long high)
{
	return low + (long long)hc_mock_below(m, (uint32_t)(high - low) + 1u);
}

/* A UUID version 7 at the story's time: 48 bits of the clock, the rest of
 * the source (02 §1). */
static void id_at(hc_mock_t *m, char out[HC_ID_TEXT])
{
	uint8_t bytes[HC_ID_BYTES];
	const uint64_t r = next(m), node = next(m);

	for(int i = 0; i < 6; i++) {
		bytes[i] = (uint8_t)(m->ms >> (8 * (5 - i)));
	}
	bytes[6] = 0x70u | (uint8_t)(r & 0x0fu);
	bytes[7] = (uint8_t)(r >> 4);
	bytes[8] = 0x80u | (uint8_t)((r >> 12) & 0x3fu);
	for(int i = 9; i < 16; i++) {
		bytes[i] = (uint8_t)(node >> (8 * (i - 9)));
	}
	hc_id_fmt(bytes, out);
}

static const char *copy(hc_mock_t *m, hc_arena *a, const char *s, size_t n)
{
	char *text = hc_arena_strdup(a, s, n);

	if(text == NULL) {
		m->broken = true;
	}
	return text;
}

const char *hc_mock_id(hc_mock_t *m)
{
	char id[HC_ID_TEXT];

	id_at(m, id);
	return copy(m, &m->arena, id, HC_ID_TEXT - 1u);
}

const char *hc_mock_keep(hc_mock_t *m, const char *s)
{
	return copy(m, &m->keep, s, strlen(s));
}

const char *hc_mock_join(hc_mock_t *m, const char *a, const char *b, const char *c)
{
	char tmp[192];
	const int n = snprintf(tmp, sizeof(tmp), "%s%s%s", a, b, c);

	if(n < 0 || (size_t)n >= sizeof(tmp)) {
		m->broken = true;
		return "";
	}
	return hc_mock_keep(m, tmp);
}

const char *hc_mock_num(hc_mock_t *m, long long v)
{
	char tmp[24];
	const int n = snprintf(tmp, sizeof(tmp), "%lld", v);

	if(n < 0 || (size_t)n >= sizeof(tmp)) {
		m->broken = true;
		return "";
	}
	return hc_mock_keep(m, tmp);
}

/* A public key's text, as the device directory will carry it: base64 of 32
 * bytes. Fixture keys, not key material — nothing is signed with them. */
void hc_mock_key(hc_mock_t *m, char out[MOCK_KEY_CHARS + 1u])
{
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned char bytes[32];
	size_t o = 0;

	for(size_t i = 0; i < sizeof(bytes); i += 8) {
		const uint64_t r = next(m);
		for(size_t j = 0; j < 8 && i + j < sizeof(bytes); j++) {
			bytes[i + j] = (unsigned char)(r >> (8 * j));
		}
	}
	for(size_t i = 0; i + 2u < sizeof(bytes); i += 3) {
		const uint32_t v = ((uint32_t)bytes[i] << 16) | ((uint32_t)bytes[i + 1u] << 8)
			| bytes[i + 2u];
		out[o++] = digits[(v >> 18) & 63u];
		out[o++] = digits[(v >> 12) & 63u];
		out[o++] = digits[(v >> 6) & 63u];
		out[o++] = digits[v & 63u];
	}
	out[o++] = digits[(bytes[30] >> 2) & 63u];
	out[o++] = digits[((bytes[30] & 0x03u) << 4) | (bytes[31] >> 4)];
	out[o++] = '=';
	out[o++] = '=';
	out[o] = '\0';
	assert(o == MOCK_KEY_CHARS);
}

/* ─────────────────────────── the clock ─────────────────────────── */

/* The civil date of a day number (Howard Hinnant's algorithm). */
static void date_of(hc_mock_t *m, uint64_t day, char out[11])
{
	char tmp[40];
	long long z = (long long)day + 719468ll;
	const long long era = (z >= 0 ? z : z - 146096) / 146097;
	const unsigned doe = (unsigned)(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const long long y = (long long)yoe + era * 400;
	const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
	const unsigned mp = (5u * doy + 2u) / 153u;
	const unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
	const unsigned mo = (mp < 10u) ? mp + 3u : mp - 9u;
	const int n = snprintf(tmp, sizeof(tmp), "%04lld-%02u-%02u", y + (mo <= 2u), mo, d);

	if(n != 10) {
		m->broken = true;
		(void)snprintf(tmp, sizeof(tmp), "0000-00-00");
	}
	memcpy(out, tmp, 11u);
}

const char *hc_mock_today(hc_mock_t *m)
{
	if(m->today[0] == '\0' || m->ms / MOCK_DAY_MS != m->day) {
		m->day = m->ms / MOCK_DAY_MS;
		date_of(m, m->day, m->today);
	}
	return m->today;
}

const char *hc_mock_after(hc_mock_t *m, int days)
{
	char date[11];

	(void)hc_mock_today(m);
	date_of(m, m->day + (uint64_t)days, date);
	return copy(m, &m->arena, date, 10u);
}

void hc_mock_tick(hc_mock_t *m, unsigned minutes)
{
	m->ms += (uint64_t)minutes * 60000u;
}

void hc_mock_next_day(hc_mock_t *m, unsigned hour)
{
	m->ms = (m->ms / MOCK_DAY_MS + 1u) * MOCK_DAY_MS + (uint64_t)hour * 3600000u;
}

void hc_mock_week_end(hc_mock_t *m)
{
	hc_arena_free(&m->arena);
	if(!hc_arena_init(&m->arena, 64u * 1024u, 0)) {
		m->broken = true;
	}
}

/* ─────────────────────────── the envelope ─────────────────────────── */

/* One event of the story: the envelope, checked as an arriving one is, and
 * the line on the stream. */
static void emit_raw(hc_mock_t *m, int dev, const char *grp, const char *type,
	const char *pay)
{
	hc_event_head head, back;
	hc_arena a;
	bool ok;

	if(m->broken) {
		return;
	}
	memset(&head, 0, sizeof(head));
	(void)snprintf(head.dev, sizeof(head.dev), "%s", m->dev[dev]);
	head.seq = ++m->seq[dev];
	hc_hlc_now(&m->hlc[(m->clock >= 0) ? m->clock : dev], m->ms, head.hlc);
	(void)snprintf(head.grp, sizeof(head.grp), "%s", (grp != NULL) ? grp : "");
	(void)snprintf(head.type, sizeof(head.type), "%s", type);
	head.version = 1;
	head.payload = pay;
	head.payload_len = strlen(pay);
	(void)snprintf(head.approved_by, sizeof(head.approved_by), "%s",
		(m->approve != NULL) ? m->approve : "");
	m->line.len = 0;
	ok = hc_event_build(&m->line, &head) && hc_buf_putc(&m->line, '\n');
	if(ok) {
		/* the check copies the whole payload into one chunk of its arena */
		ok = hc_arena_init(&a, m->line.len + MOCK_CHECK_MARGIN, 0);
	}
	if(ok) {
		ok = hc_event_check(m->line.data, m->line.len - 1u, &a, &back) && back.known;
		hc_arena_free(&a);
	}
	if(ok) {
		ok = fwrite(m->line.data, 1, m->line.len, m->out) == m->line.len;
	}
	if(ok) {
		m->events++;
	}
	else {
		(void)snprintf(m->why, sizeof(m->why), "event %zu (%s, device %d) does not pass the check",
			m->events, type, dev);
		m->broken = true;
	}
}

void hc_mock_emit(hc_mock_t *m, int dev, const char *grp, const char *type,
	bool encoded)
{
	mock_item_t *it;

	if(m->broken) {
		return;
	}
	if(!encoded) {
		(void)snprintf(m->why, sizeof(m->why), "the codec refused the %s the rules made",
			type);
		m->broken = true;
		return;
	}
	const char *pay = copy(m, &m->arena, m->pay.data, m->pay.len);

	if(pay == NULL) {
		return;
	}
	if(!m->recording) {
		emit_raw(m, dev, grp, type, pay);
		return;
	}
	it = &m->item[m->n_item];
	if(it->n == MOCK_ITEM_EVENTS) {
		(void)snprintf(m->why, sizeof(m->why), "an item grew past %d events: %s has no room",
			MOCK_ITEM_EVENTS, type);
		m->broken = true;
		return;
	}
	it->ev[it->n].type = type;
	it->ev[it->n].pay = pay;
	it->n++;
}

/* ─────────────────────────── the set-up block ─────────────────────────── */

void hc_mock_item(hc_mock_t *m)
{
	if(!m->recording) {
		return;
	}
	if(m->item[m->n_item].n > 0) {
		m->n_item++;
		m->item[m->n_item].n = 0; /* the next starts empty, whatever it held */
	}
	if(m->n_item >= MOCK_ITEM_MAX) {
		(void)snprintf(m->why, sizeof(m->why), "a proposal grew past %d items", MOCK_ITEM_MAX);
		m->broken = true;
	}
}

/* One item as a proposal carries it: {"events":[…]} (08 §3.2). */
static const char *item_text(hc_mock_t *m, const mock_item_t *it)
{
	char tmp[MOCK_TEXT];
	size_t used = 0;
	int n = snprintf(tmp, sizeof(tmp), "{\"events\":[");
	bool ok = (n > 0 && (size_t)n < sizeof(tmp));

	for(int i = 0; ok && i < it->n; i++) {
		used += (size_t)n;
		n = snprintf(tmp + used, sizeof(tmp) - used, "%s{\"t\":\"%s\",\"v\":1,\"p\":%s}",
			(i == 0) ? "" : ",", it->ev[i].type, it->ev[i].pay);
		ok = (n > 0 && (size_t)n < sizeof(tmp) - used);
	}
	if(!ok || used + (size_t)n + 3u > sizeof(tmp)) {
		(void)snprintf(m->why, sizeof(m->why), "an item of a proposal grew past %u bytes",
			(unsigned)sizeof(tmp));
		m->broken = true;
		return "";
	}
	used += (size_t)n;
	tmp[used] = ']';
	tmp[used + 1u] = '}';
	tmp[used + 2u] = '\0';
	return hc_mock_keep(m, tmp);
}

/* The recorded block leaves as the module's proposal; the scripted user
 * approves it, and the user's phone appends every item on the module's
 * behalf, one group an item, stamped approved_by (08 §3.2). */
void hc_mock_block(hc_mock_t *m, const char *kind, const char *title)
{
	static const char *items[MOCK_ITEM_MAX];
	const char *id, *grp;

	hc_mock_item(m); /* the item being written is closed too */
	m->recording = false;
	if(m->broken || m->n_item == 0) {
		return;
	}
	for(int i = 0; i < m->n_item; i++) {
		items[i] = item_text(m, &m->item[i]);
	}
	if(m->broken) {
		return;
	}
	id = hc_mock_id(m);
	m->clock = MOCK_MODULE;
	ev_proposal(m, MOCK_MODULE, id, kind, title, items, (size_t)m->n_item);
	hc_mock_tick(m, 90);
	m->clock = 0;
	ev_decide(m, 0, id, "approve");
	hc_mock_tick(m, 1);
	m->approve = m->user;
	for(int i = 0; i < m->n_item && !m->broken; i++) {
		grp = hc_mock_id(m);
		for(int e = 0; e < m->item[i].n; e++) {
			emit_raw(m, MOCK_MODULE, grp, m->item[i].ev[e].type, m->item[i].ev[e].pay);
		}
	}
	m->approve = NULL;
	m->clock = -1;
	m->n_item = 0;
}

/* A kind enters the catalog with its two names: three events, which is
 * what an item of the catalog's proposal holds (09 §5: a record has no
 * name column of its own). */
void hc_mock_kind_with_names(hc_mock_t *m, const char *en, const char *ru,
	int cls, const char *unit, const char *tracking, int unopened, int opened)
{
	mock_kind_t *k = &m->kind[m->n_kind];
	const char *id = hc_mock_id(m);

	if(m->n_kind >= MOCK_KIND_MAX || id == NULL) {
		m->broken = true;
		return;
	}
	(void)snprintf(k->id, sizeof(k->id), "%s", id);
	k->cls = cls;
	k->en = hc_mock_keep(m, en);
	k->ru = hc_mock_keep(m, ru);
	k->unit = unit;
	k->tracking = tracking;
	k->unopened = unopened;
	k->opened = opened;
	m->n_kind++;
	ev_kind(m, 0, k->id, unit, tracking, unopened, opened);
	ev_translation(m, 0, "kind", k->id, "name", "en", en);
	ev_translation(m, 0, "kind", k->id, "name", "ru", ru);
}

/* ─────────────────────────── the run ─────────────────────────── */

hc_mock_profile hc_mock_profile_of(const char *name)
{
	for(hc_mock_profile p = HC_MOCK_TINY; p < HC_MOCK_PROFILES; p++) {
		if(strcmp(name, rules[p].name) == 0) {
			return p;
		}
	}
	return HC_MOCK_PROFILES;
}

const char *hc_mock_name(hc_mock_profile profile)
{
	if(profile >= HC_MOCK_PROFILES) {
		return NULL;
	}
	return rules[profile].name;
}

bool hc_mock_run(hc_mock_profile profile, uint64_t seed, FILE *out, size_t *events,
	char *err, size_t errsz)
{
	hc_mock_t *m;
	bool ok;

	assert(out != NULL);
	assert(events != NULL);
	*events = 0;
	if(err != NULL && errsz > 0) {
		err[0] = '\0';
	}
	if(profile >= HC_MOCK_PROFILES) {
		return false;
	}
	m = calloc(1, sizeof(*m));
	if(m == NULL) {
		return false;
	}
	m->s = seed;
	m->out = out;
	m->ms = MOCK_START_MS;
	m->clock = -1;
	ok = hc_arena_init(&m->keep, 64u * 1024u, 0) && hc_arena_init(&m->arena, 64u * 1024u, 0)
		&& hc_buf_init(&m->pay, 4096u) && hc_buf_init(&m->line, 4096u);
	for(int i = 0; ok && i < MOCK_DEVS; i++) {
		id_at(m, m->dev[i]);
	}
	if(ok) {
		hc_mock_scenario(m);
	}
	if(ok && !m->broken) {
		hc_mock_life(m, &rules[profile]);
	}
	*events = m->events;
	ok = ok && !m->broken && fflush(out) == 0;
	if(!ok && err != NULL && errsz > 0) {
		(void)snprintf(err, errsz, "%s", m->why[0] != '\0' ? m->why
			: "out of memory, or a line the stream refused");
	}
	hc_buf_free(&m->line);
	hc_buf_free(&m->pay);
	hc_arena_free(&m->arena);
	hc_arena_free(&m->keep);
	free(m);
	return ok;
}

