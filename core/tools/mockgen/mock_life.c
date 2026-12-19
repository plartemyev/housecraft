/* mock_life.c — the rules of the story: a household's set-up as the
 * module's proposals, then weeks of shopping at the mix of 10 §2–3 — one
 * run a week, about eight events a line — and, where the profile asks for
 * them, the overlaps of 14 §5. Nothing here is a household's fact: the
 * names are a vocabulary, the places are codes (the repository rule). */

#include "mock_data.h"

#include <string.h>

enum { FOOD = 0, HOUSE, SHOP, TOOL };      /* the classes */
enum { MASC = 0, FEM, NEUT };              /* the gender of a Russian noun */
enum { EUR = 0, USD };                     /* the currencies */
enum { INBOX = 2 };                        /* the index in loc */
enum { BANK_EUR = 1, BANK_USD = 2, TRANSIT_EUR = 7, TRANSIT_USD = 8 }; /* the indices in account */

#define G "g"
#define ML "ml"
#define PC "pc"

/* ─────────────────────────── the vocabulary ─────────────────────────── */

/* The seed catalog: a noun a kind, in both languages of the scenario, with
 * what the rules need of it — the gender of its Russian name, for the
 * adjectives of the kinds the weeks add. */
typedef struct {
	const char *en; /* lower case */
	const char *ru; /* capitalised: a name on its own */
	const char *de, *fr, *es; /* for the five-language search test */
	int gender, cls;
	const char *unit, *tracking;
	int unopened, opened; /* shelf life, days */
} mock_noun_t;

static const mock_noun_t nouns[] = {
	{ "flour", "Мука", "Mehl", "Farine", "Harina", FEM, FOOD, G, "lot", 365, 180 },
	{ "sugar", "Сахар", "Zucker", "Sucre", "Azúcar", MASC, FOOD, G, "bulk", 1825, 0 },
	{ "rice", "Рис", "Reis", "Riz", "Arroz", MASC, FOOD, G, "lot", 365, 90 },
	{ "pasta", "Лапша", "Nudeln", "Pâtes", "Pasta", FEM, FOOD, G, "lot", 720, 180 },
	{ "oats", "Овёс", "Hafer", "Avoine", "Avena", MASC, FOOD, G, "lot", 240, 60 },
	{ "lentils", "Чечевица", "Linsen", "Lentilles", "Lentejas", FEM, FOOD, G, "lot", 365, 180 },
	{ "salt", "Соль", "Salz", "Sel", "Sal", FEM, FOOD, G, "bulk", 1825, 0 },
	{ "buckwheat", "Гречка", "Buchweizen", "Sarrasin", "Trigo sarraceno", FEM, FOOD, G, "lot", 365, 180 },
	{ "millet", "Пшено", "Hirse", "Millet", "Mijo", NEUT, FOOD, G, "lot", 270, 90 },
	{ "barley", "Перловка", "Gerste", "Orge", "Cebada", FEM, FOOD, G, "lot", 365, 180 },
	{ "coffee", "Кофе", "Kaffee", "Café", "Café", MASC, FOOD, G, "lot", 365, 60 },
	{ "tea", "Чай", "Tee", "Thé", "Té", MASC, FOOD, G, "lot", 540, 180 },
	{ "cocoa", "Какао", "Kakao", "Cacao", "Cacao", NEUT, FOOD, G, "lot", 540, 180 },
	{ "honey", "Мёд", "Honig", "Miel", "Miel", MASC, FOOD, G, "lot", 1095, 365 },
	{ "jam", "Варенье", "Marmelade", "Confiture", "Mermelada", NEUT, FOOD, G, "lot", 365, 60 },
	{ "raisins", "Изюм", "Rosinen", "Raisins secs", "Pasas", MASC, FOOD, G, "lot", 540, 180 },
	{ "walnut", "Грецкий орех", "Walnuss", "Noix", "Nuez", MASC, FOOD, G, "lot", 270, 120 },
	{ "apricot", "Курага", "Aprikose", "Abricot", "Albaricoque", FEM, FOOD, G, "lot", 365, 120 },
	{ "oil", "Масло", "Öl", "Huile", "Aceite", NEUT, FOOD, ML, "lot", 540, 180 },
	{ "vinegar", "Уксус", "Essig", "Vinaigre", "Vinagre", MASC, FOOD, ML, "bulk", 730, 365 },
	{ "soy sauce", "Соевый соус", "Sojasoße", "Sauce soja", "Salsa de soja", MASC, FOOD, ML, "lot", 730, 180 },
	{ "soap", "Мыло", "Seife", "Savon", "Jabón", NEUT, HOUSE, PC, "lot", 1095, 0 },
	{ "detergent", "Порошок", "Waschmittel", "Lessive", "Detergente", MASC, HOUSE, ML, "lot", 540, 180 },
	{ "sponge", "Губка", "Schwamm", "Éponge", "Esponja", FEM, HOUSE, PC, "bulk", 0, 0 },
	{ "trash bag", "Пакет", "Müllbeutel", "Sac poubelle", "Bolsa de basura", MASC, HOUSE, PC, "bulk", 0, 0 },
	{ "dish soap", "Средство для посуды", "Spülmittel", "Liquide vaisselle", "Lavavajillas", NEUT, HOUSE, ML, "lot", 730, 365 },
	{ "paper towel", "Бумажное полотенце", "Küchenrolle", "Essuie-tout", "Papel de cocina", NEUT, HOUSE, PC, "bulk", 0, 0 },
	{ "screw", "Шуруп", "Schraube", "Vis", "Tornillo", MASC, SHOP, PC, "bulk", 0, 0 },
	{ "nail", "Гвоздь", "Nagel", "Clou", "Clavo", MASC, SHOP, PC, "bulk", 0, 0 },
	{ "sandpaper", "Наждачная бумага", "Schleifpapier", "Papier de verre", "Papel de lija", FEM, SHOP, PC, "bulk", 0, 0 },
	{ "wood glue", "Столярный клей", "Holzleim", "Colle à bois", "Cola para madera", MASC, SHOP, ML, "lot", 730, 180 },
	{ "electrical tape", "Изолента", "Isolierband", "Ruban isolant", "Cinta aislante", FEM, SHOP, PC, "bulk", 0, 0 },
	{ "drill bit", "Сверло", "Bohrer", "Foret", "Broca", NEUT, SHOP, PC, "bulk", 0, 0 },
	{ "cordless drill", "Дрель", "Akkuschrauber", "Perceuse sans fil", "Taladro inalámbrico", FEM, TOOL, PC, "unit", 0, 0 },
	{ "hammer", "Молоток", "Hammer", "Marteau", "Martillo", MASC, TOOL, PC, "unit", 0, 0 },
	{ "step ladder", "Стремянка", "Trittleiter", "Escabeau", "Escalera", FEM, TOOL, PC, "unit", 0, 0 },
	{ "screwdriver", "Отвёртка", "Schraubendreher", "Tournevis", "Destornillador", FEM, TOOL, PC, "unit", 0, 0 },
};
#define NOUNS ((int)(sizeof(nouns) / sizeof(nouns[0])))

/* What the weeks add to a name: an adjective before the English noun, one
 * that agrees in gender after the Russian one. */
typedef struct {
	const char *en; /* capitalised */
	const char *masc, *fem, *neut; /* lower case */
} mock_adjective_t;

static const mock_adjective_t kitchen[] = {
	{ "Organic", "органический", "органическая", "органическое" },
	{ "Whole-grain", "цельнозерновой", "цельнозерновая", "цельнозерновое" },
	{ "Vanilla", "ванильный", "ванильная", "ванильное" },
	{ "Smoked", "копчёный", "копчёная", "копчёное" },
	{ "Black", "чёрный", "чёрная", "чёрное" },
	{ "White", "белый", "белая", "белое" },
	{ "Red", "красный", "красная", "красное" },
	{ "Green", "зелёный", "зелёная", "зелёное" },
	{ "Golden", "золотистый", "золотистая", "золотистое" },
	{ "Brown", "коричневый", "коричневая", "коричневое" },
	{ "Dark", "тёмный", "тёмная", "тёмное" },
	{ "Light", "светлый", "светлая", "светлое" },
	{ "Fresh", "свежий", "свежая", "свежее" },
	{ "Frozen", "замороженный", "замороженная", "замороженное" },
	{ "Dried", "сушёный", "сушёная", "сушёное" },
	{ "Roasted", "обжаренный", "обжаренная", "обжаренное" },
	{ "Salted", "солёный", "солёная", "солёное" },
	{ "Unsalted", "несолёный", "несолёная", "несолёное" },
	{ "Sweet", "сладкий", "сладкая", "сладкое" },
	{ "Mild", "мягкий", "мягкая", "мягкое" },
	{ "Strong", "крепкий", "крепкая", "крепкое" },
	{ "Instant", "растворимый", "растворимая", "растворимое" },
	{ "Classic", "классический", "классическая", "классическое" },
	{ "Baby", "детский", "детская", "детское" },
};
#define KITCHEN ((int)(sizeof(kitchen) / sizeof(kitchen[0])))

static const mock_adjective_t workshop[] = {
	{ "Stainless", "нержавеющий", "нержавеющая", "нержавеющее" },
	{ "Galvanised", "оцинкованный", "оцинкованная", "оцинкованное" },
	{ "Steel", "стальной", "стальная", "стальное" },
	{ "Wooden", "деревянный", "деревянная", "деревянное" },
	{ "Plastic", "пластиковый", "пластиковая", "пластиковое" },
	{ "Rubber", "резиновый", "резиновая", "резиновое" },
	{ "Compact", "компактный", "компактная", "компактное" },
	{ "Heavy-duty", "усиленный", "усиленная", "усиленное" },
	{ "Universal", "универсальный", "универсальная", "универсальное" },
	{ "Long", "длинный", "длинная", "длинное" },
	{ "Short", "короткий", "короткая", "короткое" },
	{ "Thin", "тонкий", "тонкая", "тонкое" },
	{ "Round", "круглый", "круглая", "круглое" },
	{ "Flat", "плоский", "плоская", "плоское" },
	{ "Adjustable", "регулируемый", "регулируемая", "регулируемое" },
	{ "Magnetic", "магнитный", "магнитная", "магнитное" },
};
#define WORKSHOP ((int)(sizeof(workshop) / sizeof(workshop[0])))

/* ─────────────────────────── the set-up ─────────────────────────── */

static const char *unit_of(hc_mock_t *m, const char *code)
{
	static const char *const codes[] = { "g", "kg", "ml", "l", "pc" };

	for(int i = 0; i < 5; i++) {
		if(strcmp(codes[i], code) == 0) {
			return m->unit[i];
		}
	}
	return m->unit[4];
}

/* A name in both languages of the scenario: two translation events. */
static void names(hc_mock_t *m, const char *entity, const char *id, const char *en,
	const char *ru)
{
	ev_translation(m, 0, entity, id, "name", "en", en);
	ev_translation(m, 0, entity, id, "name", "ru", ru);
}

/* A new id, copied where the household keeps it. */
static void take_id(hc_mock_t *m, char out[HC_ID_TEXT])
{
	const char *id = hc_mock_id(m);

	(void)snprintf(out, HC_ID_TEXT, "%s", (id != NULL) ? id : "");
}

static const char *derived_id(hc_mock_t *m, const char *base, unsigned tag,
	char out[HC_ID_TEXT]);

static const char *capital(hc_mock_t *m, const char *s)
{
	char first[2] = { (char)(s[0] - 'a' + 'A'), '\0' };

	return hc_mock_join(m, first, s + 1, "");
}

/* Units, currencies, the accounts and the suppliers: one record an item. */
static void block_money(hc_mock_t *m)
{
	static const struct { const char *code, *dimension; long long factor; } units[] = {
		{ "g", "mass", 1 }, { "kg", "mass", 1000 }, { "ml", "volume", 1 },
		{ "l", "volume", 1000 }, { "pc", "piece", 1 },
	};
	static const struct { const char *en, *ru, *type, *currency; } accounts[] = {
		{ "Cash", "Наличные", "asset", "EUR" },
		{ "Bank", "Банк", "asset", "EUR" },
		{ "Bank, dollars", "Банк, доллары", "asset", "USD" },
		{ "Groceries", "Продукты", "expense", "EUR" },
		{ "Household", "Хозяйство", "expense", "EUR" },
		{ "Groceries, dollars", "Продукты, доллары", "expense", "USD" },
		{ "Household, dollars", "Хозяйство, доллары", "expense", "USD" },
		{ "In transit", "В пути", "in_transit", "EUR" },
		{ "In transit, dollars", "В пути, доллары", "in_transit", "USD" },
		{ "Conversion clearing", "Конвертация", "equity", "EUR" },
		{ "Conversion clearing, dollars", "Конвертация, доллары", "equity", "USD" },
	};
	static const struct { const char *en, *ru; } suppliers[] = {
		{ "The corner shop", "Магазин у дома" },
		{ "The online store", "Интернет-магазин" },
	};
	char id[HC_ID_TEXT];

	m->recording = true;
	m->n_item = 0;
	m->item[0].n = 0;
	for(int i = 0; i < 5; i++) {
		hc_mock_item(m);
		take_id(m, id);
		m->unit[i] = hc_mock_keep(m, id);
		ev_measure_unit(m, 0, units[i].code, units[i].dimension, units[i].factor);
	}
	m->currency[EUR] = "EUR";
	m->currency[USD] = "USD";
	hc_mock_item(m);
	ev_currency(m, 0, "EUR", 2);
	hc_mock_item(m);
	ev_currency(m, 0, "USD", 2);
	for(int i = 0; i < 7; i++) {
		hc_mock_item(m);
		take_id(m, id);
		m->account[i] = hc_mock_keep(m, id);
		ev_account(m, 0, m->account[i], accounts[i].type, accounts[i].currency);
		names(m, "account", m->account[i], accounts[i].en, accounts[i].ru);
	}
	/* the in-transit and clearing accounts and the exchange rate follow as */
	(void)id;
	for(int i = 0; i < MOCK_SUPPLIERS; i++) {
		hc_mock_item(m);
		take_id(m, id);
		m->supplier[i] = hc_mock_keep(m, id);
		ev_supplier(m, 0, m->supplier[i]);
		names(m, "supplier", m->supplier[i], suppliers[i].en, suppliers[i].ru);
	}
	hc_mock_block(m, "import", "Units, currencies, accounts and suppliers");
}

/* The in-transit and clearing accounts for the two currencies (D23, 04 §2.2)
 * and one exchange rate, as plain module records after the proposal so the
 * generator's seeded story and profile event counts of the weeks stay the
 * same shape; ids derive from the cash account without drawing the RNG. */
static void setup_money_extra(hc_mock_t *m)
{
	static const struct { const char *en, *ru, *type, *cur; } extra[] = {
		{ "In transit", "В пути", "in_transit", "EUR" },
		{ "In transit, dollars", "В пути, доллары", "in_transit", "USD" },
		{ "Conversion clearing", "Конвертация", "equity", "EUR" },
		{ "Conversion clearing, dollars", "Конвертация, доллары", "equity", "USD" }
	};
	char id[HC_ID_TEXT];

	for(int i = 0; i < 4; i++) {
		(void)derived_id(m, m->account[0], (unsigned)(10 + i), id);
		m->account[7 + i] = hc_mock_keep(m, id);
		ev_account(m, 0, m->account[7 + i], extra[i].type, extra[i].cur);
		names(m, "account", m->account[7 + i], extra[i].en, extra[i].ru);
	}
	(void)derived_id(m, m->account[0], 20u, id);
	ev_fx_rate(m, 0, NULL, hc_mock_keep(m, id), hc_mock_today(m), "EUR", "USD",
		1080000, "provider", NULL);
}

/* The places: a property, a house, its rooms and what stands in them. The
 * code is the label (02 §5). */
static void block_locations(hc_mock_t *m)
{
	static const struct {
		const char *en, *ru, *code, *type, *environment;
		int parent; /* -1: a root */
		bool inbox;
	} places[] = {
		{ "The property", "Участок", "S", "site", NULL, -1, false },
		{ "The house", "Дом", "B", "building", "heated", 0, false },
		{ "Inbox", "Входящие", "B-01", "room", "heated", 1, true },
		{ "Kitchen", "Кухня", "B-02", "room", "heated", 1, false },
		{ "Pantry", "Кладовая", "B-03", "room", "ambient", 1, false },
		{ "Workshop", "Мастерская", "B-04", "room", "ambient", 1, false },
		{ "Pantry shelf A", "Полка кладовой A", "B-03-1", "furniture", NULL, 4, false },
		{ "Pantry shelf B", "Полка кладовой B", "B-03-2", "furniture", NULL, 4, false },
		{ "Kitchen shelf", "Кухонная полка", "B-02-1", "furniture", NULL, 3, false },
		{ "Workshop rack A", "Стеллаж A", "B-04-1", "furniture", NULL, 5, false },
		{ "Workshop rack B", "Стеллаж B", "B-04-2", "furniture", NULL, 5, false },
		{ "Tool board", "Щит для инструментов", "B-04-3", "furniture", NULL, 5, false },
	};

	m->recording = true;
	m->n_item = 0;
	m->item[0].n = 0;
	for(int i = 0; i < MOCK_LOCS; i++) {
		hc_mock_item(m);
		take_id(m, m->loc[i]);
		ev_location(m, 0, m->loc[i], (places[i].parent >= 0) ? m->loc[places[i].parent] : NULL,
			places[i].code, places[i].type, places[i].environment, places[i].inbox, i);
		names(m, "location", m->loc[i], places[i].en, places[i].ru);
	}
	hc_mock_block(m, "stock", "Storage locations");
}

/* The seed catalog: a kind with its two names, an item. */
static void block_catalog(hc_mock_t *m)
{
	m->recording = true;
	m->n_item = 0;
	m->item[0].n = 0;
	for(int i = 0; i < NOUNS; i++) {
		hc_mock_item(m);
		hc_mock_kind_with_names(m, capital(m, nouns[i].en), nouns[i].ru, nouns[i].cls,
			unit_of(m, nouns[i].unit), nouns[i].tracking, nouns[i].unopened, nouns[i].opened);
	}
	hc_mock_block(m, "catalog", "The seed catalog");
}

/* Who is who: two people, their users, and the devices — a device's own
 * record is its own event, for a device is the authority of its row
 * (14 §3); settings are the admin's. */
static void household(hc_mock_t *m)
{
	static const char *const kinds[MOCK_DEVS] = { "client", "client", "module" };
	char person[2][HC_ID_TEXT], user[2][HC_ID_TEXT], key[HC_IDENTITY_PK_TEXT];

	for(int i = 0; i < 2; i++) {
		take_id(m, person[i]);
		take_id(m, user[i]);
		ev_person(m, 0, person[i]);
		hc_mock_tick(m, 1);
		ev_app_user(m, 0, user[i], (i == 0) ? "admin" : "member", person[i]);
		hc_mock_tick(m, 1);
	}
	m->user = hc_mock_keep(m, user[0]);
	for(int d = 0; d < MOCK_DEVS; d++) {
		hc_identity_public_text(&m->id[d], key);
		ev_device(m, d, m->dev[d], (d < 2) ? user[d] : NULL,
			(d == MOCK_MODULE) ? "module" : "phone", kinds[d], key);
		hc_mock_tick(m, 1);
	}
	ev_setting(m, 0, "default_currency", "\"EUR\"");
	ev_setting(m, 0, "languages", "[\"en\",\"ru\"]");
	hc_mock_tick(m, 5);
}

/* Where a class lives and what its lines are booked on. */
static void classes(hc_mock_t *m)
{
	m->cls[FOOD] = (mock_class_t){ 6, 2, 3, false };
	m->cls[HOUSE] = (mock_class_t){ 8, 1, 4, false };
	m->cls[SHOP] = (mock_class_t){ 9, 2, 4, false };
	m->cls[TOOL] = (mock_class_t){ 11, 1, 4, true };
}

void hc_mock_scenario(hc_mock_t *m)
{
	classes(m);
	household(m);
	block_money(m);
	setup_money_extra(m);
	block_locations(m);
	block_catalog(m);
}

/* ─────────────────────────── shopping ─────────────────────────── */

/* A kind the week adds (W3): the noun under an adjective, in both
 * languages — one that agrees with the Russian noun. */
static const mock_kind_t *new_kind(hc_mock_t *m)
{
	const mock_noun_t *n = &nouns[hc_mock_below(m, (uint32_t)(NOUNS - 4))];
	const mock_adjective_t *a = (n->cls == SHOP) ? &workshop[hc_mock_below(m, WORKSHOP)]
		: &kitchen[hc_mock_below(m, KITCHEN)];
	const char *ru = a->neut;

	if(n->gender == MASC) {
		ru = a->masc;
	}
	else if(n->gender == FEM) {
		ru = a->fem;
	}
	hc_mock_kind_with_names(m, hc_mock_join(m, a->en, " ", n->en),
		hc_mock_join(m, n->ru, " ", ru), n->cls, unit_of(m, n->unit), n->tracking,
		n->unopened, n->opened);
	if(m->broken || m->n_kind == 0) {
		return NULL;
	}
	return &m->kind[m->n_kind - 1];
}

static bool tracked_lot(const mock_kind_t *k);

/* What a line buys: now and then a kind the catalog did not have — in five
 * lines of a hundred the first year, a fifth less every two years (W3) —
 * else one of the catalog: tracked as lots in seven lines of ten (W2), and
 * tools rarely. */
static const mock_kind_t *pick_kind(hc_mock_t *m, const hc_mock_rules *r)
{
	const mock_kind_t *k = NULL;
	const bool lot = hc_mock_chance(m, 70);
	int pct = r->new_kind - (int)(m->runs / 104u);

	if(pct < 1) {
		pct = 1;
	}
	if(hc_mock_chance(m, (uint32_t)pct)) {
		return new_kind(m);
	}
	for(int tries = 0; tries < 6; tries++) {
		k = &m->kind[hc_mock_below(m, (uint32_t)m->n_kind)];
		if(k->cls != TOOL && (tracked_lot(k) == lot || tries == 5)) {
			break;
		}
	}
	return k;
}

/* What a line of the kind brings, in the base unit. */
static long long quantity(hc_mock_t *m, const mock_kind_t *k)
{
	static const long long grams[] = { 500, 1000, 1000, 2000 };
	static const long long millilitres[] = { 250, 500, 500, 1000 };

	if(strcmp(k->tracking, "unit") == 0) {
		return 1;
	}
	if(strcmp(k->unit, m->unit[0]) == 0) {
		return grams[hc_mock_below(m, 4u)];
	}
	if(strcmp(k->unit, m->unit[2]) == 0) {
		return millilitres[hc_mock_below(m, 4u)];
	}
	return hc_mock_between(m, 1, 12);
}

/* The price of one base unit, in minor units of the line's currency: never
 * below one, for it is an integer (02 §1). */
static long long price(hc_mock_t *m, const mock_kind_t *k)
{
	if(k->cls == TOOL) {
		return hc_mock_between(m, 1500, 9900);
	}
	if(k->cls == HOUSE) {
		return hc_mock_between(m, 40, 900);
	}
	if(k->cls == SHOP) {
		return hc_mock_between(m, 5, 120);
	}
	return hc_mock_between(m, 1, 9);
}

static bool tracked_lot(const mock_kind_t *k)
{
	return strcmp(k->tracking, "lot") == 0;
}

static bool tracked_unit(const mock_kind_t *k)
{
	return strcmp(k->tracking, "unit") == 0;
}

/* What one run shares: the group and the records every line names. */
typedef struct {
	const char *grp, *on, *order, *delivery, *txn, *dtxn;
	int cur; /* the currency of the run */
} mock_run_t;

/* One line of the run: bought, booked, delivered and taken into the inbox,
 * and the days after it planned for follow_through(). Returns what the
 * line is booked for. */
static long long line(hc_mock_t *m, int dev, const mock_run_t *x,
	const hc_mock_rules *r)
{
	mock_run_line_t *l = &m->run_line[m->n_line];
	mock_lot_t *lot_rec;
	const mock_kind_t *k = pick_kind(m, r);
	const mock_class_t *c;
	const char *lot = NULL, *unit = NULL, *expires = NULL;
	const char *expense, *batch;
	long long qty, cost;

	if(m->broken || k == NULL) {
		return 0;
	}
	if(m->n_line >= MOCK_LINES_MAX) {
		m->broken = true;
		return 0;
	}
	memset(l, 0, sizeof(*l));
	l->move_day = -1;
	l->open_day = -1;
	l->out_day[0] = -1;
	l->out_day[1] = -1;
	c = &m->cls[k->cls];
	expense = m->account[c->expense + 2 * x->cur];
	l->kind = (int)(k - m->kind);
	take_id(m, l->line);
	qty = quantity(m, k);
	cost = price(m, k);
	l->qty = qty;
	l->left = qty;
	l->home = c->home + (int)hc_mock_below(m, (uint32_t)c->homes);
	ev_order_line(m, dev, x->grp, l->line, x->order, k->id, qty, cost,
		m->currency[x->cur], expense);
	ev_split(m, dev, x->grp, hc_mock_id(m), x->dtxn, expense, qty * cost, k->id,
		m->loc[c->home]);
	if(tracked_unit(k)) {
		take_id(m, l->unit);
		unit = l->unit;
	}
	else if(tracked_lot(k)) {
		lot_rec = &m->lot[m->next_lot % MOCK_LOT_RING];
		take_id(m, lot_rec->id);
		memcpy(l->lot, lot_rec->id, HC_ID_TEXT);
		lot = l->lot;
		lot_rec->kind = l->kind;
		lot_rec->loc = INBOX;
		lot_rec->qty = qty;
		m->next_lot++;
		if(k->unopened > 0) {
			expires = hc_mock_after(m, k->unopened);
		}
		/* opened in the week by six lots of the seven tracked */
		l->open_day = hc_mock_chance(m, 86) ? (int)hc_mock_between(m, 1, 5) : -1;
	}
	/* put away (W4): the day of the run, or the next, or not this week */
	if(hc_mock_chance(m, 80)) {
		l->move_day = hc_mock_chance(m, 70) ? 0 : 1;
	}
	/* consumption (W5): once, and in three lines of ten twice */
	if(!tracked_unit(k)) {
		l->out_day[0] = (int)hc_mock_between(m, 1, 6);
		if(l->out_day[0] < 6 && hc_mock_chance(m, 30)) {
			l->out_day[1] = (int)hc_mock_between(m, (long long)l->out_day[0] + 1, 6);
		}
	}
	l->counted = hc_mock_chance(m, 20);
	batch = hc_mock_join(m, "B", hc_mock_num(m, hc_mock_between(m, 1000, 9999)), "");
	ev_delivery_line(m, dev, x->grp, hc_mock_id(m), x->delivery, l->line, k->id, qty,
		lot, x->on, expires, batch, cost, m->currency[x->cur], unit, m->loc[l->home]);
	if(unit == NULL) {
		ev_stock_in(m, dev, x->grp, k->id, lot, m->loc[INBOX], qty, l->line);
	}
	/* the rest of W7: now and then a wish for the next run, seldomer a note */
	if(hc_mock_chance(m, 4)) {
		ev_wish(m, dev, x->grp, hc_mock_id(m), k->id, qty, "wanted", "manual", NULL);
	}
	else if(hc_mock_chance(m, 1)) {
		ev_note(m, dev, x->grp, hc_mock_id(m),
			hc_mock_join(m, "Check the price of ", k->en, " next time"), "kind", k->id);
	}
	m->n_line++;
	return qty * cost;
}
static void follow_through(hc_mock_t *m, const hc_mock_rules *r);

/* The overlaps of 14 §5, on two lots of the run: of one, phone 1 consumes
 * before phone 0 counts it; of the other, both phones take the same day,
 * each offline. */
static void plan_clashes(hc_mock_t *m)
{
	int a = -1, b = -1;

	for(int i = 0; i < m->n_line && b < 0; i++) {
		if(m->run_line[i].lot[0] == '\0') {
			continue;
		}
		if(a < 0) {
			a = i;
		}
		else {
			b = i;
		}
	}
	if(a < 0) {
		return;
	}
	m->run_line[a].out_day[0] = 4;
	m->run_line[a].out_day[1] = -1;
	m->run_line[a].counted = true;
	m->run_line[a].late = true;
	if(b >= 0) {
		m->run_line[b].out_day[0] = 5;
		m->run_line[b].out_day[1] = -1;
		m->run_line[b].counted = false;
		m->run_line[b].both = true;
	}
}

/* A deterministic sibling id of base for an extra event of the same run:
 * it keeps the story's RNG stream untouched (so profiles stay what they
 * were) and is a valid uuid7: the last eight hex digits are mixed with tag. */
static const char *derived_id(hc_mock_t *m, const char *base, unsigned tag,
	char out[HC_ID_TEXT])
{
	unsigned tail = 0;

	(void)m;
	for(int i = 0; i < 8; i++) {
		const char c = base[28 + i];
		const unsigned v = (c >= '0' && c <= '9') ? (unsigned)(c - '0')
			: (unsigned)(c - 'a' + 10);
		tail = (tail << 4) | v;
	}
	tail ^= 0x9e3779b9u * (tag + 1u);
	memcpy(out, base, 36);
	(void)snprintf(out + 28, 9, "%08x", tail & 0xffffffffu);
	out[36] = '\0';
	return out;
}

/* One shopping run (W1): an over-the-counter purchase written in one group
 * — the order, its payment with a ledger split a line, and the delivery
 * that takes everything into the inbox (02 §7.2). In five runs one is paid
 * in the other currency. */
static void run(hc_mock_t *m, int dev, const hc_mock_rules *r)
{
	mock_run_t x;
	long long total = 0;

	char dtxn_id[HC_ID_TEXT], split_ids[3][HC_ID_TEXT];
	const char *bank_split = NULL;
	x.cur = (m->runs % 5u == 4u) ? USD : EUR;
	x.on = hc_mock_today(m);
	x.grp = hc_mock_id(m);
	x.order = hc_mock_id(m);
	x.txn = hc_mock_id(m);
	x.delivery = hc_mock_id(m);
	m->n_line = 0;
	x.dtxn = derived_id(m, x.txn, 1u, dtxn_id);
	(void)derived_id(m, x.txn, 2u, split_ids[0]);
	(void)derived_id(m, x.txn, 4u, split_ids[2]);
	ev_order(m, dev, x.grp, x.order, x.on, m->supplier[x.cur], "delivered",
		m->currency[x.cur]);
	ev_txn(m, dev, x.grp, x.txn, x.on, m->currency[x.cur], m->supplier[x.cur], "order",
		NULL);
	ev_order_payment(m, dev, x.grp, x.order, x.txn);
	ev_delivery(m, dev, x.grp, x.delivery, x.on, x.order, m->loc[INBOX]);
	ev_txn(m, dev, x.grp, x.dtxn, x.on, m->currency[x.cur], m->supplier[x.cur],
		"delivery", NULL);
	for(int i = 0; i < r->lines && !m->broken; i++) {
		total += line(m, dev, &x, r);
		if(i % 10 == 9) {
			hc_mock_tick(m, 1); /* a minute at the till for ten lines */
		}
	}
	/* the payment: the bank into in transit; the delivery: in transit into
	 * the expense accounts of the lines */
	const int transit = (x.cur == EUR) ? TRANSIT_EUR : TRANSIT_USD;
	bank_split = hc_mock_id(m); /* the one id the run always drew here */
	ev_split(m, dev, x.grp, split_ids[0], x.txn,
		m->account[transit], total, NULL, NULL);
	ev_split(m, dev, x.grp, bank_split, x.txn,
		m->account[(x.cur == EUR) ? BANK_EUR : BANK_USD], -total, NULL, NULL);
	ev_split(m, dev, x.grp, split_ids[2], x.dtxn,
		m->account[transit], -total, NULL, NULL);
	if(r->clashes) {
		plan_clashes(m);
	}
}

/* The search fixture of 10 §7: numbered variants of the seed nouns with
 * names in five languages (the 14 §4 search test), each a kind and five
 * translation events. */
static void catalog_variants(hc_mock_t *m, int count)
{
	static const char *const langs[5] = { "en", "ru", "de", "fr", "es" };

	m->clock = 0;
	for(int i = 0; i < count && !m->broken; i++) {
		const mock_noun_t *n = &nouns[i % NOUNS];
		const char *tag = hc_mock_num(m, i / NOUNS + 1);
		const char *const names[5] = {
			hc_mock_join(m, capital(m, n->en), " ", tag),
			hc_mock_join(m, n->ru, " ", tag),
			hc_mock_join(m, n->de, " ", tag),
			hc_mock_join(m, n->fr, " ", tag),
			hc_mock_join(m, n->es, " ", tag)
		};
		const char *id = hc_mock_id(m);
		if(id == NULL || m->n_kind >= MOCK_KIND_MAX) {
			m->broken = true;
			break;
		}
		mock_kind_t *k = &m->kind[m->n_kind++];
		(void)snprintf(k->id, sizeof(k->id), "%s", id);
		ev_kind(m, 0, id, unit_of(m, n->unit), n->tracking, n->unopened,
			n->opened);
		for(int l = 0; l < 5; l++) {
			ev_translation(m, 0, "kind", id, "name", langs[l], names[l]);
		}
	}
}

void hc_mock_life(hc_mock_t *m, const hc_mock_rules *r)
{
	for(int week = 0; week < r->weeks && !m->broken; week++) {
		const int shopper = (r->phones > 1 && week % 2 == 1) ? 1 : 0;

		hc_mock_next_day(m, 10);
		run(m, shopper, r);
		if(!m->broken) {
			follow_through(m, r);
		}
		hc_mock_week_end(m);
		m->runs++;
	}
	if(r->catalog > 0 && !m->broken) {
		ev_setting(m, 0, "languages", "[\"en\",\"ru\",\"de\",\"fr\",\"es\"]");
		hc_mock_tick(m, 5);
		catalog_variants(m, r->catalog);
	}
}
/* What one taking leaves of a line: a fifth to three fifths of the rest. */
static long long share(hc_mock_t *m, long long left)
{
	long long take = (left * hc_mock_between(m, 20, 60)) / 100;

	if(left > 0 && take == 0) {
		take = 1;
	}
	return (take > left) ? left : take;
}

/* Both phones take of the lot the same day, each offline: one takes the
 * last of it as it knew it, the other a third — the level goes below zero
 * until a count (02 §6.2). */
static void both_take(hc_mock_t *m, mock_run_line_t *l, const mock_kind_t *k,
	const char *lot)
{
	const long long third = l->qty / 3;

	hc_mock_tick(m, (unsigned)hc_mock_between(m, 1, 120));
	ev_stock_out(m, 0, NULL, k->id, lot, m->loc[l->home], l->left, "consumed");
	ev_stock_out(m, 1, NULL, k->id, lot, m->loc[l->home], third, "consumed");
	l->left -= third;
}

/* One line on one of the days after the run: put away, opened, consumed —
 * by either phone where there are two. */
static void day_of_line(hc_mock_t *m, const hc_mock_rules *r, int i, int day)
{
	mock_run_line_t *l = &m->run_line[i];
	const mock_kind_t *k = &m->kind[l->kind];
	const bool unit = tracked_unit(k);
	const char *lot = (l->lot[0] != '\0') ? l->lot : NULL;
	const int who = (r->phones > 1 && hc_mock_chance(m, 50)) ? 1 : 0;
	long long take;

	if(l->move_day == day) {
		hc_mock_tick(m, (unsigned)hc_mock_between(m, 1, 40));
		if(unit) {
			ev_unit_move(m, who, NULL, l->unit, m->loc[l->home], "ok");
		}
		else {
			ev_stock_move(m, who, NULL, k->id, lot, m->loc[INBOX], m->loc[l->home], l->qty);
		}
	}
	if(l->open_day == day) {
		hc_mock_tick(m, (unsigned)hc_mock_between(m, 1, 60));
		ev_lot_open(m, who, NULL, lot, hc_mock_today(m));
	}
	for(int c = 0; c < 2; c++) {
		if(l->out_day[c] != day) {
			continue;
		}
		if(l->both) {
			both_take(m, l, k, lot);
			continue;
		}
		take = share(m, l->left);
		if(take > 0) {
			hc_mock_tick(m, (unsigned)hc_mock_between(m, 5, 90));
			ev_stock_out(m, l->late ? 1 : who, NULL, k->id, lot, m->loc[l->home], take,
				"consumed");
			l->left -= take;
		}
	}
}

/* The week's counts (W6): what the shelves hold as the rules believe, and
 * now and then a little off, as shelves are. */
static void counts(hc_mock_t *m, const hc_mock_rules *r)
{
	for(int i = 0; i < m->n_line && !m->broken; i++) {
		mock_run_line_t *l = &m->run_line[i];
		const mock_kind_t *k = &m->kind[l->kind];
		const int who = l->late ? 0 : ((r->phones > 1 && hc_mock_chance(m, 50)) ? 1 : 0);
		long long seen = l->left;

		if(!l->counted || tracked_unit(k)) {
			continue;
		}
		if(seen < 0) {
			seen = hc_mock_between(m, 0, l->qty / 4);
		}
		else if(hc_mock_chance(m, 12)) {
			seen += hc_mock_between(m, 1, l->qty / 5);
		}
		hc_mock_tick(m, 2);
		ev_stock_count(m, who, NULL, k->id, (l->lot[0] != '\0') ? l->lot : NULL,
			m->loc[l->home], seen, hc_mock_today(m));
	}
}

/* The same kind edited on both phones, apart: one sets the pack, the other
 * the specifications — both stand, for a field is its newest event's — and
 * on the pack they disagree: the later edit wins (14 §5). */
static void edit_clash(hc_mock_t *m)
{
	const mock_kind_t *k = &m->kind[hc_mock_below(m, (uint32_t)(NOUNS - 4))];
	const char *specs = (k->cls == SHOP) ? "{\"diameter_mm\":4}"
		: (k->cls == HOUSE) ? "{\"scent\":\"neutral\"}" : "{\"origin\":\"organic\"}";

	ev_kind_pack(m, 0, k->id, k->unit, k->tracking, 500);
	hc_mock_tick(m, 3);
	ev_kind_specs(m, 1, k->id, k->unit, k->tracking, specs);
	hc_mock_tick(m, 3);
	ev_kind_pack(m, 1, k->id, k->unit, k->tracking, 1000);
	hc_mock_tick(m, 2);
}

/* The six days after the run, by what was planned of every line. */
static void follow_through(hc_mock_t *m, const hc_mock_rules *r)
{
	for(int day = 0; day <= 6 && !m->broken; day++) {
		if(day > 0) {
			hc_mock_next_day(m, 8);
		}
		for(int i = 0; i < m->n_line && !m->broken; i++) {
			day_of_line(m, r, i, day);
		}
		if(day == 6) {
			counts(m, r);
			if(r->clashes && !m->broken) {
				edit_clash(m);
			}
		}
	}
}
