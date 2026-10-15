# Spells: every spell of the game, and the spell book UI

Master list for the whole spell system, written 2026-10-15 from `table.spells.h4d` (`H4_SPELL_LIST=all` prints it: 180 spells with a level; 60 more ids are
creature abilities and potions). Same rules as the other plans: one item at a time, traced in heroes4.exe, built, tested headlessly where possible, deployed to
`local/patched-runtime`, and **checked by the user in the game before the next one starts**. Findings go into `local/h4-modding-reference/` (ADVENTURE_MAP.md §59
for adventure casting, COMBAT.md §28 on for battle casting, TOWN_SCREEN.md "The book's look" for the book).
Status: ⬜ to do · 🔧 built, waiting for the user's check · ✅ confirmed · ⏸ parked · ❔ needs details.

The battle half keeps its own, finer list: [COMBAT_SPELLS_PLAN.md](COMBAT_SPELLS_PLAN.md) (S1-S8). This file adds the adventure half (A), the book and its
windows (U), the sources of spells (L) and the per-spell checklist (below), and orders the battle items by the spells they finish.

## What exists already

- Table: `Game::Spells::info` (level, cost, school, power Base/Increase/Per Level, the flags: adventure / combat / blessing / curse / damage / summoning / teachable ...).
- The hero's spell power (`powerPercent`, `power`), the known spells (bitset, 188 ids), learning from guilds, shrines, schools, Dream Teacher.
- The spell book window `showSpellBook` (twelve spells a spread, category and school bookmarks, an Information page per spell) for both adventure and battle.
- Adventure casting: Mana, Pathfinding, Endurance, Town Gate (ADVENTURE_MAP.md §59). Battle casting: the single-target blessings and curses (S1), the eight
  single-target damage spells (S3), all with their animations.

## The spells by what they need (180 with a level)

| Group | Spells (id) | Item |
|---|---|---|
| Single-target blessings / curses already in `CombatEffects` | Bless 10, Curse 23, Haste/Speed 55/104, Slow 105, Weakness 185, Stone Skin-likes, Fortune 48, Mirth 148, Sorrow 145, Misfortune 102, Slayer 140, Giant Strength 51, Dragon Strength 33, the Wards 117-121, Spiritual Armor 58, Blur 109, Precision 115, Bloodlust 13, Fire Shield 42, First Strike 45, Snake Strike 143, Fatigue 141, Disrupting Ray 128, Aging 1, Acid 0, Choking Gas 50, Quickness 122, Cat Reflexes 130, Poison Attack 112 ... | S2 (which targets / refusals) |
| Single-target damage | Magic Fist 72, Magic Arrow 71, Ice Bolt 63, Fire Bolt 39, Lightning 69, Disintegrate 26, Implosion 65, Holy Word 61 | S3 🔧 |
| Area damage | Sparks 14, Fireball 43, Inferno 66, Fire Ring 41, Demon Fire 67, Armageddon 4, Chain Lightning 17, Holy Shout 32, Life Drain 68, Plague 110, Poison 111 | S4 |
| Army-wide blessings / curses | Mass Bless 80, Mass Curse 82, Mass Speed 87, Mass Slow 96, Mass Fortune 86, Mass Misfortune 89, Mass Weakness 100, Mass Sorrow 98, Mass Fervor 99, Mass Slayer 95, Mass Precision 90, Mass Blur 127, the Mass Wards 91-94, Mass First/Snake Strike 85/97, Mass Forgetfulness 52, Celestial Armor 29, Defender 31, Prayer 114, Unholy Song 34, Bloodfrenzy 12, Mana Flare 77, Sanctuary 137 | S4 |
| Removal / transfer | Dispel 27, Mass Dispel 83, Cancellation 15, Mass Cancellation 81, Exorcism 35, Mass Exorcism 84, Steal Enchantment 150, Steal All 149, Anti-Magic 3, Magic Mirror 74, Magic Leech 73, Power Drain 113, Spell Shackle 147, Necromancy Ward 135 | S5 |
| Healing / life | Bind Wound 8, Heal 56, Mass Healing 88, Regeneration 131, Divine Intervention 30, Resurrection 133, Rebirth 129, Guardian Angel 53, Immortality 116, Martyr 79, Sacrifice 136, Vampiric Touch 182, Heavenly Shield 16, Retribution 59, Pain Mirror 106 | S5 |
| Control | Blind 11, Confusion 21, Cowardice 22, Berserk 6, Hypnotize 62, Charm 138, Stun 154, Terror 180, Song of Peace 144, Panic 107, Cloud of Confusion 19, Forgetfulness 47, Despair 25, Wasp Swarm 174, Hand of Death 54, Banish 5, Aura of Fear 36 | S5 |
| Battlefield | Teleport 178, Displacement 28, Quicksand 123, Smoke 142, Flight 46, Bind Flyer 7, Terrain Walk 179 | S4 (fields) |
| Summons | Skeletons 125, Ghost 124, Vampires 126, Animate Dead 2, Death Call 24, Illusion 64, Phantom Image 18, the 21 `Summon <creature>` 155-187, Imp/Cerberus/Devil ... | S5 |
| Adventure | Mana 76 ✅, Pathfinding 108 ✅, Endurance 132 ✅, Town Gate 181 ✅(🟡), Bind Wound 8, Heal 56, Regeneration 131, Divine Intervention 30, Mass Healing 88, Luck 70, Morale 103, Strength 153, Freezing Attack 49, Immortality 116, Mire 101, Summon Ship 158, Visions 183, Water Walk 184 | A1-A6 |
| Never in a book | Mana Leech 78, Stone Gaze 152, Frozen 186, the potions' effects, Fear/Fire Aura Effect ... (abilities and potions) | S7 |

## Adventure items

| # | Item | Status | Notes |
|---|---|---|---|
| A1 | The heals: Bind Wound, Heal, Regeneration, Simple Healing (`FUN_00506560`), Divine Intervention, Mass Healing (`FUN_00507440`): who they can be cast on, the chooser, hit points restored per army member, the refusal texts | 🔧-10-15 (ADVENTURE_MAP.md §59a). Traced and built; headless `H4_TEST_HEAL`. 🟡 The chooser for several wounded members (U2), wounds not healing by themselves, the garrison keeping no wounds. |
| A2 | The potion-like boosts cast as spells: Luck, Morale, Strength, Freezing Attack, Immortality, Health, Speed (`FUN_00507E00`) with the member chooser | ✅ | Same effect ids as the potions (`FUN_00865580`). |
| A3 | Mire (`FUN_00508300`): the target hero picker, half movement next turn | ✅ | |
| A4 | Summon Ship (`FUN_00507910`) and Water Walk: the refusals (`no_boats_available`, `not_adjacent_to_water`), the boat placed at the caster | ✅ | Shipyard code exists (ADVENTURE_MAP.md §58). |
| A5 | Visions: the army-reveal effect on the caster; Town Gate's missing parts (all levels, the first-pass filter, entering the town, aboard a ship) | ✅ | |
| A6 | Adventure Spells page of the book: castable flags per spell, the refusal when the hero has too few points, no-hero armies, the cost modifiers (`FUN_0073ADF0`) | ✅ | |
| A7 | The enemy hero's scroll / artifact charges as a spell source (`FUN_005058B0` takes charges) | ❔ | |

## Spell book and window items (U)

| # | Item | Status | Notes |
|---|---|---|---|
| U1 | Compare the book against heroes4.exe page by page: bookmarks (All / Adventure / Combat / Blessings / Curses / Schools), spell points display, page turning art and sounds, hover texts, the `Cast` button on a page | ✅ | TOWN_SCREEN.md 1462-1570 has the layout; the check is by screenshots of the original. |
| U2 | The spell target windows: `t_dialog_adv_spell_target` (UI.md 1861) - picking a hero / army for Mana, Mire, the boosts | 🔧 | Needed by A1-A3. |
| U3 | The battle side: the panel's spell points, Cast Spell / Cancel Spell, the messages on the combat log, the cast cursors per target kind (S2) | ⬜ | |
| U4 | The hero window's Spell Book button (UI.md 1798 notes it is missing) and the spells a hero knows shown as the original shows them | ✅ | |

## Sources of spells (L)

| # | Item | Status | Notes |
|---|---|---|---|
| L1 | Parchments: learning on equip (needs equipping in the engine); scrolls | ⬜ | BUG_FIX_PLAN 26 left it. |
| L2 | Spells from creature abilities (S7) and artifacts that grant spells | ⬜ | |

## Battle items

See [COMBAT_SPELLS_PLAN.md](COMBAT_SPELLS_PLAN.md): S1 ✅, S2 ⬜ (the target rules for every spell above), S3 🔧, S4 area/army/field, S5 summons + removal + control,
S6 sounds, S7 creatures that cast, S8 the computer casting. When one of them is built, tick the spells it finished in the table above.

## Per-spell checklist

For each spell: the cost (with modifiers) · the power formula · what it can target (and the refusal text) · the resist roll · the duration · what it changes
(the numbers in `CombatEffects`) · its animation and sound · how it looks in the book (icon, line) · whether the computer casts it · an entry in the doc.
