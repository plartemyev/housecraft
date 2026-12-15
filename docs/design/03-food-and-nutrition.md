# Food and nutrition

Status: draft v2 (2026-12-16). Related decisions: D8 (the cookbook as the primary
source, held as data), D9 (corpus kept separate). Builds on the records in 02; feeds
the projections in 04.

## 1. Goals

- Know what food we have, where, and in what condition (expiry, opened or sealed).
- Plan menus for a family from recipes whose quantities are verified, with the
  gross-to-net yields of institutional cooking.
- Check a menu against a balanced baseline: energy, macro- and micronutrients,
  allergens and intolerances, flavour variety.
- Know which tools and appliances each recipe needs and whether we have them.
- Drive purchase plans and projections from the menu (04 §4.2).

## 2. Model

### 2.1 Food kind block

A food kind adds nutrition facts and `is_ingredient` to the common kind fields
(02 §3.1); allergens, antinutrients and flavours use the kind's tag sets, and
`storage_class` and `shelf_life` are those same kind fields.

| Field | Meaning |
| --- | --- |
| `nutrition_per_100g` | Map of nutrient key → amount, per 100 g of edible portion as bought, raw |
| `nutrition_source` | Dataset the values came from (national tables, USDA FoodData Central, label) |
| `is_ingredient` | Can appear in a recipe line |

Nutrient keys (integer, fixed point, unique): `energy` (kJ), `protein`, `fat`,
`carbs`, `sugars`, `fibre`, `water`, `alcohol` (g); optional fatty-acid breakdown;
vitamins `vit_a_rae`, `vit_d`, `vit_e`, `vit_k`, `vit_b1`, `vit_b2`, `vit_b3`,
`vit_b5`, `vit_b6`, `folate`, `vit_b12`, `vit_c`, `vit_p`, `choline`,
`carotenoids`; minerals `min_na`, `min_k`, `min_ca`, `min_p`, `min_mg`, `min_fe`,
`min_zn`, `min_i`, `min_se`, `min_cu`, `min_mn`.

### 2.2 Yield rules

| Field | Meaning |
| --- | --- |
| `applies_to` | Kind or kind class ("potato", "beef, category 1") |
| `prep` | `peeled`, `trimmed`, `boned`, `filleted`, `soaked`, `boiled`, `stewed`, `fried`, `sautéed`… |
| `season` | Optional validity period; potato waste grows through the storage season |
| `cold_waste` | Fraction lost before cooking |
| `hot_loss` | Fraction of the net weight lost in cooking |
| `source` | Citation |

```
net     = gross × (1 − cold_waste)      // what goes into the pot
cooked  = net × (1 − hot_loss)          // what reaches the plate
```

Rules chain for composite preparation (peel, then boil). Stock is always deducted at
the **gross** amount; nutrients are computed on the **net** amount.

### 2.3 Recipe

| Field | Meaning |
| --- | --- |
| `name`, `category` | Appetizer, soup, main (meat, fish, other), garnish, sauce, dough, filling, dessert, drink, preserve |
| `source` | `{document, locator, licence}`: where it came from and whether it may be republished |
| `derived_from` | Household adaptation of another recipe record |
| `serves` | Base number of portions the lines are written for |
| `yield` | Expected output: mass or volume per portion, or count (pies) |
| `lines[]` | `{kind_id or recipe_id, qty gross, yield_rule_id?, note}`. Sub-recipes (broth, sauce, dough) are references, so the model is a graph and a sauce is written once |
| `steps[]` | `{position, text, time_min?, temp_c?, equipment[], power, safety_note?}` |
| `requires[]` | Tool and appliance kinds that must be at hand (2.4) |
| `tags[]` | Flavour tags, season, diet tags (`vegetarian`, `gluten-free`…) |
| `derived` | Nutrients per portion, allergens, cost at last prices, prep and total time — computed, never typed |

Step text is display text in translations; its verbatim source text and language tag
stay separate (09 §5).

`power` on a step is one of `mains` (oven, dishwasher-class load), `generator-ok`
(≤ 2 kW), `gas`, `open-fire`, `none`. It lets the menu planner answer "what can we
cook while the generator is off".

### 2.4 Tools and appliances

The manual names its equipment on every workplace and in most recipes. In
Housecraft, `requires[]` points at kinds in a `kitchen` category, which the inventory
already tracks as units. A feasibility check marks a recipe *not cookable now* when
a required unit is missing or has a status other than `ok`.

## 3. From recipe to stock

Cooking a menu item deducts gross quantities, choosing lots first-expiry-first-out
within the right storage class. Worked on the manual's borsch (recipe 60), whose
per-portion laying is given in the text: flour 5 g, potatoes 120 g, cabbage 80 g,
beetroot 60 g, onion 5 g, carrot 10 g for a 600 g portion.

For a batch of six portions: potatoes 6 × 120 = 720 g leave the cellar bin. At the September–October
waste rate of 25 % that is 180 g of peel and 540 g into the pot. The manual runs the
same arithmetic for 600 diners (72 kg → 18 kg waste → 54 kg) and uses the peeled
weight to plan pot filling; the household uses it to plan portions. A `menu.cooked`
event records what was actually cooked, and its group of `stock.out` events does the
deduction.

## 4. Nutrition baseline for a family

### 4.1 Norm sets

A `NormSet` row is `{source, group, values{nutrient → daily amount}}`. A group is
defined by age band, sex, physiological state (pregnancy, lactation) and activity
level. Several sets are stored side by side; the household picks a default.

| Source | Role |
| --- | --- |
| The 1980 field cookbook, chapter I | **Primary**: the norms its recipes were designed against (table below). Which source is primary is an installation setting (D8) |
| A national normative document, for example RF МР 2.3.1.0253-21, "Нормы физиологических потребностей в энергии и пищевых веществах для различных групп населения Российской Федерации" (2021) | Rows the cookbook does not have: children, the elderly, pregnancy and lactation, activity levels. A borrowed row is marked provisional in the register (D22) |
| FAO/WHO/UNU, *Human energy requirements* (Report of a Joint Expert Consultation, Rome 2001, published 2004) | Energy by basal-metabolic-rate × activity-level equations for all ages; cross-check and interpolation between table rows |
| WFP general food basket | Floor for the emergency menu cycle: population-level planning at 2,100 kcal per person per day, with 10–12 % of energy from protein and 17 % from fat |

**The register of disagreements.** Where sources contradict each other — a daily
allowance, how to thaw meat, a yield figure — the disagreement is recorded as a
`source_conflict` row: the topic, the sources, a status (`parked`, `debated`,
`resolved`) and, once decided, the resolution. Until a row is resolved the system
uses the primary source and shows a *disputed* flag next to it. Nothing overrides
the primary source silently, and none of it is code.

**Which row is used** (D22). The cookbook's row first. Where the cookbook has none —
children, the elderly, pregnancy and lactation — a row from a national normative
document, marked provisional in the register. Where no source has a row, a
coefficient derived from the adult row, marked derived. How to derive age-specific
norms from adult norms is a subject of later research; the register is where the
derived rows will be debated.

Allergies and intolerances are a capability of the design, not a fact to collect
while designing: a person profile carries them (02 §8.1), every recipe derives its
allergens from its lines, and a menu that contains an allergen of an eater is flagged
as a hard failure (4.3). A household without allergies simply leaves the lists empty.

Official normative documents are facts to type in with a citation. The cookbook's
values, as printed:

| Nutrient | Daily amount in the manual |
| --- | --- |
| Energy | 2,850 kcal for a normal adult; more for heavy physical work |
| Protein | 80–100 g, at least 50 g of animal origin; 12–15 % of energy |
| Fat | 80–100 g, of which 25–31 % vegetable; about 26 % of energy |
| Carbohydrates | 400–500 g, with sugars 50–100 g and starch 400–450 g (the subtotals exceed the total as printed); 52–65 % of energy |
| Minerals | Ca 0.8–1.0 g, P 1–1.5 g, K 2.5–5 g, Na 4–6 g, Fe 15–20 mg, Mg 0.3–0.5 g, iodide 0.1–0.2 mg |
| Vitamins | B1 1.5–2.0 mg, B2 2.0–2.5 mg, B6 2–3 mg, B12 2–5 µg, niacin 15–26 mg, folacin 0.2–0.5 mg, choline 0.5–1 g, C 50–70 mg, P 25 mg, A 1.5–2.5 mg with carotenoids 3–5 mg, D 100–400 IU (2.5–10 µg), E 10–20 mg, K 0.2–3.0 mg |
| Water | 1.75–2.2 l |

The cookbook prints one adult row. Where it differs from later recommendations —
its vitamin D figure reads low, for example — the difference becomes a row in the
register, parked until debated.

### 4.2 Person profile and consumer units

A `Person` carries the fields needed to pick a norm row plus diet tags, allergens,
intolerances and dislikes. The family baseline is the sum of its members. To scale an
institutional recipe, each person gets a **consumer unit**:

```
cu(person)     = energy_requirement(person) ÷ energy_requirement(reference adult)
recipe portions = Σ cu of the eaters        // appetite multipliers optional
requirement(n) = Σ persons norm(person, n)   // for each nutrient n
```

This is the "scale it down for a family" step: a recipe written for a 2,850 kcal
adult is scaled by the ratio of needs, not by head count.

### 4.3 Adequacy checks on a menu

Per person-day and per cycle average, the planner compares `intake(n)` (sum of the
cooked recipes' nutrients, scaled) with `requirement(n)` and reports:

- coverage ratio per nutrient, flagged below a configurable floor (default 80 % on a
  cycle average) and energy outside ±10 %;
- nutrients above an upper limit where the norm set defines one (sodium);
- allergens and intolerances against each eater's profile: a hard flag, not a warning;
- flavour variety: no repeated main flavour profile within a day, a mix of heavy and
  light dishes over the cycle;
- equipment and power feasibility (2.3, 2.4).

Nutrients are computed on raw edible weights. Cooking losses of vitamins (retention
factors per nutrient and method) are a later refinement.

### 4.4 Antinutrients

Qualitative tags on ingredients, each with typical sources and the mitigation that
the kitchen can apply. They are information for menu variety, not medical advice.

| Tag | Typical sources | Mitigation in the kitchen |
| --- | --- | --- |
| Phytates | Whole grains, legumes, nuts, seeds | Soaking, sprouting, fermentation (sourdough) |
| Oxalates | Sorrel, spinach, rhubarb, beet greens | Boiling and discarding the water; calcium with the meal |
| Lectins | Raw or undercooked legumes | Thorough boiling |
| Goitrogens | Cabbage family, raw | Cooking; adequate iodine |
| Trypsin inhibitors | Soy and other legumes | Heat treatment |
| Cyanogenic glycosides | Bitter cassava, fruit-kernel kernels | Avoidance, processing |
| Purines | Organ meats, some fish, yeast | Moderation for susceptible people |
| Histamine | Oily fish stored warm | Cold chain |
| Glycoalkaloids (solanine) | Green and sprouted potatoes | Store dark, peel, cut out green parts |
| Nitrates | Some leafy and root vegetables; some well water | Source control |

The manual already applies several of these: it sorts out green and sprouted
potatoes because of solanine, lists fish whose roe is toxic, and sautés carrot so
that carotene dissolves in fat. Those become tags and notes on kinds.

### 4.5 Allergens and flavours

- Allergens follow the 14 groups of Annex II to Regulation (EU) No 1169/2011 (cereals
  containing gluten, crustaceans, eggs, fish, peanuts, soybeans, milk, nuts, celery,
  mustard, sesame, sulphites, lupin, molluscs); the EAEU labelling regulation carries
  an equivalent list, checked against the seed data during preparation. A recipe's
  allergens are the union over its lines.
- Flavours are a small controlled vocabulary: the five basic tastes with intensity,
  plus profile tags such as `rich`, `light`, `fresh`, `sour`, `smoky`, `spicy-hot`,
  `herbal`, `sweet`. A recipe carries up to three dominant tags; the planner uses
  them for variety and for personal likes and dislikes.

## 5. Menu planning

A `Menu` is a date range with a name and a type (`normal`, `season`, `emergency`).
`MenuItem`s assign a recipe to a date and meal with the eaters. From the menu the
system derives:

1. ingredient requirements per day and week, gross;
2. a stock check against on-hand lots and a list of shortfalls into the shopping
   list (`source: menu`);
3. adequacy checks (4.3);
4. projected food cost at last observed prices (04).

Planning reserves nothing. Stock is deducted only by `menu.cooked`, with the actual
quantities and the lots actually opened.

## 6. The 1980 field cookbook as a data source

The book in question: *Руководство по приготовлению пищи в воинских частях и
учреждениях Советской Армии и Военно-Морского Флота*, Военное издательство, Москва,
1980 (approved 1978). It is the kind of literature the project wants: recipes
designed against nutrition norms, with the kitchen equipment for each workplace and
with yield tables for every raw material.

### 6.1 What it contains

| Part | Content | Use for Housecraft |
| --- | --- | --- |
| Ch. I | Nutrients, daily norms of an adult, sources, effects of cooking and storage | Historical norm set; qualitative retention notes |
| Ch. II | Shift handover including equipment inventory lists; workplace equipment (figures 1–12); labour norms for vegetable preparation; water, product and output tables (tables 1–6); portioning of meat and fish; serving rules | Tool vocabulary; preparation-time norms; yield rules |
| Ch. III | Cold processing: vegetables by cut shape (table 7), dried and frozen produce, grains and legumes, meat cuts (table 8), by-products, poultry, about forty fish species with composition, defrosting and desalting regimes | Preparation vocabulary and parameters |
| Ch. IV | Heat treatment: boiling, frying with fat ratios and temperatures, stewing, baking, sautéing; changes in nutrients; spices and condiments | Step vocabulary: time, temperature, equipment |
| Ch. V–XII | 390 numbered dishes: appetizers 1–51, soups 52–123, sauces 124–164, meat 165–221, fish 222–239, garnishes 240–280, cottage cheese and eggs 281–314, dough 315–360, sweet dishes and drinks 361–390 | Recipes |
| Ch. XIII | Dietetic cooking, dishes 391–416 | Diet tags |
| Ch. XIV | Concentrates, dried vegetables, dry potato purée, canned and freeze-dried dishes, frozen dishes; 30 daily ration kits of four dishes each | Emergency menu templates |
| Appendices 1–4 | Equipment operation; waste, semi-finished and cooked output per 100 g for meat, poultry, fish and vegetables by season; can marking; per-portion laying norms for appetizers, soups, sauces and cottage-cheese dishes, in two ration variants | Yield rules; recipe lines |

The book does not print the soldier's ration itself; it works with laying charts
("раскладка продуктов") and refers to ration norms.

### 6.2 What to extract

| Book content | Housecraft record |
| --- | --- |
| Appendix 2 and tables 3–6: waste and output per 100 g | `YieldRule` rows, with season where the book varies it (potato waste 20 % in August, 25 % in September–October, 30 %, 35 %, 40 % from 1 March) |
| Appendix 4: laying norms per portion | Recipe lines, with the ration variant recorded |
| Recipes in chapters V–XIII | `Recipe` records; cross-references such as "cook as for vinaigrette (1)" become `recipe_id` lines and shared steps |
| Ch. II and Appendix 1: equipment lists and machine models | Kitchen tool and appliance kinds; `requires` vocabulary |
| Ch. II labour norms (per person-hour: potato trimming 18 kg, cabbage 80 kg, beetroot and carrot 8 kg, onion 7 kg) | Preparation-time estimates |
| Ch. I, III, IV handling rules | Storage and handling rules (§7); step notes |
| Ch. XIV kits 1–30 | Emergency cycle templates |

### 6.3 Scaling to a family

- Portions: soups of 600 g or 500 g and main dishes for a heavy-labour adult become
  consumer-unit portions (4.2).
- Batch effects: recipes are written for canteens serving hundreds of diners in
  30–400 l boilers. Soaking
  and steaming times for porridges, evaporation in soups and oven loads are
  size-dependent. The book's figures are the starting point; the household re-tests
  them at family size and records the result as a `derived_from` variant.
- Equipment: potato peelers, vegetable cutters, mashers and universal drives become
  hand tools or small appliances; `requires` lists are rewritten.
- Period ingredients: tomato powder, bouillon paste, dill oil and canned goods by
  assortment number get modern equivalents, recorded as substitutions on the lines.
- Norms: which set is primary is an installation setting. Here the cookbook is
  (D8); the rows it lacks are borrowed as in 4.1.

### 6.4 Quality control

- The scanned tables OCR badly (Appendix 4 is a soup of digits); transcribe from the
  page images by hand.
- The book has misprints: the daily figure for vitamin B1 is printed under a heading
  naming B2, pyridoxine is labelled B2, and the carbohydrate subtotals exceed the
  total. Verify each number against the scan and keep a corrections list.
- Some food-safety practices conflict with modern guidance. The book thaws frozen
  meat on hooks in the kitchen and by-products at 15–20 °C; USDA's guidance names
  refrigerator, cold water and microwave thawing and warns against the counter. Each
  such conflict is a row in the register (4.1): the book's instruction stays primary
  and is shown with a *disputed* flag until the debate settles it.

### 6.5 Copyright

The book is credited to named individual authors and was published in 1980; assume
it is still protected. Consequences, pending proper advice:

- The scan lives in the private folder of the repository, outside git (01 §9).
- The public repository ships the schema, the tools and cited facts (yield
  percentages, norm values as typed data), not the book's text or page scans.
- Recipes intended for publication are rewritten in the household's own words with a
  citation, or come from sources whose licence allows it.

The corpus is therefore a separate dataset, not part of the application.

### 6.6 Pipeline

1. Choose the dishes to transcribe first. For this household they come from the
   cookbook itself (D8); another household brings its own sources.
2. Transcribe laying norms and steps from the scans; map every ingredient to a kind
   and every preparation to a yield rule.
3. Compute nutrients per portion; record the result as `derived`.
4. Cook, weigh and adjust; store the adjusted version as a `derived_from` variant.
5. Repeat for the emergency cycle from the kits in chapter XIV.

## 7. Storage rules and expiry

Kinds carry a storage class and shelf-life fields; locations carry an environment
(02 §5.1). From these the system derives:

- alerts: expiring within N days, expired, opened longer than `opened_days`, using
  effective expiry `min(expires_on, opened_on + opened_days)`;
- mismatches: a lot stored where the environment contradicts its class (frozen goods
  in an ambient room, potatoes in a heated pantry);
- handling rules as records `{applies_to, rule, source}`, for example vegetable
  storage at 1–3 °C and 85–90 % relative humidity, peeled potatoes in cold water for
  no more than four hours, both from the book; disagreements with modern sources go
  to the `source_conflict` register (4.1), and the primary source stays shown with a
  *disputed* flag until the debate settles it.

## 8. Resilience view

- Days of cover per food category at the current menu, and at the emergency cycle.
- Whether the emergency cycle can be cooked with the generator off, from the `power`
  class of its steps.
- Seasonal notes: in a long winter, fresh greens disappear from the book's menus and
  it relies on sauerkraut, potatoes, dried fruits and rosehip; the planner can track
  vitamin C and D coverage through the cold season explicitly.

## 9. References

- МР 2.3.1.0253-21: [Garant](https://www.garant.ru/products/ipo/prime/doc/402716140),
  [КонсультантПлюс](https://www.consultant.ru/document/cons_doc_LAW_395381),
  [Техэксперт](https://docs.cntd.ru/document/608629034).
- FAO/WHO/UNU 2004, *Human energy requirements*:
  <https://www.fao.org/4/y5686e/y5686e00.htm>.
- WFP food basket: <https://www.wfp.org/stories/wfp-food-basket>;
  Food Security Cluster handbook, food assistance:
  <https://handbook.fscluster.org/docs/561-food-assistance>.
- Regulation (EU) No 1169/2011: <https://eur-lex.europa.eu/eli/reg/2011/1169/oj/eng>.
- USDA FSIS, *The Big Thaw — Safe Defrosting Methods*:
  <https://www.fsis.usda.gov/food-safety/safe-food-handling-and-preparation/food-safety-basics/big-thaw-safe-defrosting-methods>.
- The 1980 field cookbook: a scan of 256 pages, kept privately, outside the public
  repository.
