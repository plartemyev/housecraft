# Localization

Status: draft v1 (2026-12-16). Related decision: D11 (full localization from the
design stage). Touches every document; the data model side is in 02 §1.
Written first for the parked web client; its formats and plurals came from the
browser's `Intl`, which the native client replaces with ICU4C (D55, 12 §8).

## 1. Goals

- English is the development language and the reference catalog; Russian is the
  first proper localization. Both ship from the first line; other languages are
  added as data.
- Locale per user. A family may be multilingual: one member works in Russian, another
  in English, on the same data.
- Installation-wide defaults (time zone, default currency, enabled languages) with
  per-user overrides (languages, preferred currency, formats).
- Nothing about a language is in code: strings, plural rules, formats and names are
  data.

## 2. Layers

| Layer | What is localized | Where it lives |
| --- | --- | --- |
| Interface | Buttons, labels, messages, errors, units | Message catalogs |
| Formats | Numbers, currencies, dates, relative time, lists, sort order | ICU4C locale data and formatter (D55, 12 §8) |
| Data names | Names of kinds, locations, categories, recipes, accounts, suppliers | `translation` rows |
| Reference data | Category tree, nutrients, allergens, tools, recipe categories | Seed data with translations |
| Server output | Labels, exports, API messages, notifications | The same catalogs |
| Generated text | Draft text from the vision model, advice from a local model | Fixed structured output; names as printed |

## 3. Message catalogs

- One JSON file per language: key → text. Text may contain named placeholders
  (`{count}`, `{name}`) and plural forms chosen by a CLDR category.
- Plural categories follow the locale's CLDR plural rules, chosen by ICU4C (12 §8):
  Russian needs *one*, *few*, *many*; English *one*, *other*. No plural rules are
  hand-coded.
- The same catalogs are loaded by the core on every device and on the hub, so server
  and client never disagree on a term.
- Message catalogs, placeholders and layout stay ours; ICU4C is the only third-party
  localization library (D55, 12 §8).
- Keys are stable identifiers (`stock.needs_count`), never the English text.

## 4. Locale resolution

A user has an ordered list of locales (`["ru", "en"]`). Lookup falls back along the
list, then to the installation's default, then to English, then shows the key.
Missing strings are counted in tests (§11).

## 5. Localizable data

- Every display name is a `translation` row `{entity, entity_id, field, lang, text}`.
  A record with no translation in the user's languages still shows: the fallback
  chain picks another language.
- Entering a name: the user types in whatever language; the field is stored under
  the user's primary language. A second language can be added any time; a
  "missing translation" view lists what is untranslated for an enabled language.
- Search matches every language and every alias, so "мука" and "flour" find the same
  kind, and a receipt title in Russian matches a kind named in English through its
  alias.
- Imports arrive in one language (the cookbook's recipes are Russian); translations
  are added gradually without blocking use.
- Source text that must stay as written (a step from a book, a marketplace title) is
  kept verbatim with its language tag, separate from translations.

## 6. Formats

- Numbers and amounts through ICU4C's number formatter: decimal comma in Russian,
  thousands separators per locale.
- Money is shown in its own currency first and converted into the user's preferred
  next to it (04 §2.4); never converted silently.
- Dates use ICU4C's date formatter in the installation's time zone unless the user
  overrides it; first day of week and calendar from the locale; relative time
  ("in 3 days") from ICU4C's relative-time formatter, which also takes care of
  Russian forms after numerals.
- Sorting uses ICU4C's collator so that Cyrillic and Latin sort naturally.
- Units and package sizes have localized symbols and plural forms.

## 7. Seed data and sources

Categories, nutrients, allergen groups, tag vocabularies, tool names and recipe
categories ship with names in Russian and English as data files. Recipe and norm
sources are referenced by their original titles; translated titles are added when
available.

## 8. Input aids

- Aliases carry their own script: a kind may have a Russian name, an English alias
  and a transliterated alias.
- Transliterated search ("muka" for "мука") is a later convenience; it is a table of
  alias pairs, not code.

## 9. Server side

- When the hub returns, it chooses a language from the user's locales (for a client
  token), then `Accept-Language`, then the installation default, then English, then
  the key.
- API responses carry machine-readable codes and a localized message in the chosen
  language; localized names come either in the requested language or as a map of all
  available languages, by parameter (08).
- Exports follow the language of the user who asked. Labels are different: they print
  in one language chosen for the installation, because a shelf label must look the
  same whoever prints it. The name is optional; the code is what identifies the place,
  and it always contains digits (02 §5).

## 10. Layout and input

- Russian strings run longer than English: no fixed widths, buttons and table cells
  wrap, navigation collapses.
- System fonts only; Android's system fonts cover Cyrillic everywhere.
- Text direction is taken from the locale, so a right-to-left language needs no
  layout rewrite later.
- Numeric fields accept the decimal separator of the input locale and tolerate both.

## 11. Process

- No string in code: a lint check fails on a literal in a view.
- Write native prose, not word-for-word transfer: where the target language has a
  native term or idiom for a concept, use it; keep a source-language word only when
  no native equivalent exists (a name, standard, or established technical term).
- Every catalog key must exist in every shipped language: checked in continuous
  integration, with an allowed-missing list for work in progress.
- A pseudo-locale test renders the interface with expanded strings to catch layout
  breaks before a translator sees them.
- New features are written with both languages from the start; translation debt is
  visible, not invisible.

## 12. Languages after the first release

Planned, not in the first release (D31): Chinese, French, Dutch, Arabic, Portuguese.
Decisions taken now so that they cost nothing later:

- **Plurals.** Catalogs hold any plural category a language needs, not only the ones
  Russian and English use: Arabic has six, Chinese one. ICU4C picks the category.
- **Direction.** Text direction comes from the locale, so Arabic needs no structural
  change; layouts that mirror are written without left and right assumptions.
- **Search text is normalized when stored**: Unicode compatibility normalization,
  case folding, and a separate search column with diacritics stripped. *Crème* then
  matches *creme*, and Chinese can be searched by substring, because there are no
  word boundaries to split on.
- **Numeric input is normalized too**, so digits typed in Arabic forms are accepted.
- **Typography comes from the platform and the catalogs**, never from string
  concatenation: the French spaces before `: ; ? !` and the thousands separator are
  produced by ICU4C and by the message texts.
- **Fonts.** System fonts only. Chinese and Arabic are covered by Android's system
  fonts; a bundled CJK font would be too large to ship.
- **Seed data** gains names in a new language as translations arrive; nothing else
  changes.

No localization question is open.
