# Inventory: artifacts, staffs and potions

Started 2026-10-17 at the user's request ("lets implement the inventory system with artifacts staffs and potions"). Same rules as the
other plans: one item at a time, traced in heroes4.exe, built, tested headlessly where possible, deployed to `local/patched-runtime`, and
**checked by the user in the game before the next one starts**. Findings go into `local/h4-modding-reference/ARTIFACTS.md` and UI.md
(the army screen). Status: ⬜ to do · 🔧 built, waiting for the user's check · ✅ confirmed · ⏸ parked · ❔ needs details.

## What exists already

- `table.artifacts.h4d` read for names, help, pick-up text, cost (`findArtifactText`), the icons (`artifactIcon`), parchments and scrolls
  carrying a spell (`spellArtifact`).
- Artifacts on the map: placed and random artifacts, piles, chests, backpacks, skeletons, medicine wagons (ARTIFACTS.md 2 / 3), picked up into
  a flat list on the hero (`kingdom.heroes[..].artifacts`), script `give_artifact` / `has_artifact`, the Blacksmith selling gear and
  potions to a garrison's creature stacks (their packs), battle booty into the winner's list.
- The army screen draws the doll (`layers.dialog.army.<alignment>_<might|magic>_<gender>`) and ten backpack slots with what the hero
  carries; the Sort Potions button toggles. **Nothing is equipped and no artifact does anything.**
- Map heroes' own artifacts (the map file's 14 slots + backpack, ARTIFACTS.md 1) are skipped when the map is read.

## What heroes4.exe has (first look, 2026-10-17)

- 14 equipment slots (`Head`, `Neck`, `torso`, `shoulders`, `Feet`, `Left Hand`, `Right Hand`, `Bow`, `Left Ring`, `Right Ring`,
  `Misc_1..4`) and the backpack; the table's `Slot` column: Head, Neck, Torso, Shoulders, Feet, Left Hand, Right Hand, **Both Hands**
  (the staffs), Bow, Ring, Miscellaneous, Potion, Backpack (fragments).
- The effects are a hardcoded table (`default_artifacts.cpp`, `t_artifact_definition`) of `t_artifact_prop` effects - about 60 kinds:
  attack / defense / damage, movement, income, creature growth, skills, spell lists, spell cost and power, **spell charges** (the wands and
  the casting staffs: N points at the start of a battle, +M a round), cast once in combat, give ability, combined (sets), fragments.
- Visitors that sum them for the hero (`get_artifact_damage_modifier.cpp`: weapon, armor, spell cost, spell power, skill power, income,
  magic weapon, terrain, movement, resistance; `check_artifact_influence.cpp`).
- Potions: `drink.spells` (drunk by a hero), `t_potion_missile_spell` (thrown in battle), `t_stack_with_backpack` (creatures carrying them).

## Items

| # | Item | Status | Notes |
|---|---|---|---|
| I1 | Equipping: the hero's 14 slots and backpack as data; the army screen's doll and backpack with drag and drop (which slot takes what, Both Hands, either ring, the four misc slots, swapping, the fitting-slot highlight), the backpack's scroll bar, Sort Potions, right-click help on a carried artifact; map heroes start with their editor artifacts; where a picked-up artifact goes | ✅ | 2026-10-17 (ARTIFACTS.md 4), confirmed by the user 2026-10-17. Traced the slots (t_hero +0xAC, 14 x 0x5C; the name table 0x0097C520: bow, feet, head, left ring, misc 1-4, neck, right ring, left hand, shoulders, torso, right hand; types 15 both hands, 16 backpack, 17 potion, 18 misc, 19 ring), the fit test `FUN_00537B00`, equip `FUN_0072A330`, auto-equip `FUN_0072A4F0` (rings: right first), the army screen's drag cells (`t_drag_artifact_source`, `FUN_0052DF90`, the dialog's handlers at 0x0097AD08: drop `FUN_005370F0` - the slot's old artifact onto the pointer, staffs freeing the left hand -, lift `FUN_00537650`), the highlight `FUN_00537A30`, the scroll bar (a row of two a step, `FUN_00537E50`), parchments teaching their spell (`FUN_007263A0` / `FUN_007260A0`, damage_modifier_*.misc), finds (`FUN_0051DBF0`: worn when a slot is free, never a potion). Built: `game_inventory`, worn slots beside the backpack, map heroes' editor artifacts (60 maps checked, every one fits its slot), the doll, highlight, backpack scroll bar and wheel, drag or click-to-attach, swaps, Sort Potions keeping potions at the bottom, right-click help; finds, scripts, the Seaman's Hat and spoils count worn ones. Checked headlessly (`H4_TEST_INVENTORY`). 🟡 Which army member a find goes to (`FUN_0051D400` valuation, I2 / I3); the stricter fit mode (dialog vtable +0x7C); a staff dropped with both hands full (the original seems to lose the right hand's - here it stays on the pointer); script give_artifact and shop purchases still go to the backpack (not traced). |
| I2 | Moving artifacts between armies' members: onto another hero's or a creature's ring on the army screen, two armies meeting, a garrison and its visitors; creature packs (what a creature may carry) | 🔧 | 2026-10-17 (ARTIFACTS.md 4g). Traced: every stack carries a backpack and the screen shows the selected one's, creatures too (`FUN_00538090` / `FUN_005362C0`); a drop on a ring (`FUN_00642F80`) gives the artifact to any stack with a count - the army screen's validator `FUN_00529680` lets every artifact through - a hero receiving it as a find (worn when a slot is free, `FUN_0072A6F0`), a creature carrying it; the backpack takes new artifacts at its **front** (`FUN_00652850`); rows of another player are locked (`FUN_00538880`: nothing lifted, the strict fit) - not reachable yet; merges append the pack, splits start empty. Built: the selected creature's pack in the ten cells (lift, drop, scroll, Sort Potions, right-click help), drops on any ring of either row - the played army, two armies meeting, a town's garrison and gate -, finds and other receipts at the backpack's front, I9 joining for the receiving hero. Checked headlessly (`H4_TEST_RING_DROP=<ring>:<keyword>,..` with `--shot-map <map> center@army@slot<n> <out.bmp>`). 🟡 Not artifacts, found on the way: a split stack should keep its luck / morale bonuses and spell effects, a merge keep only those both stacks had (`FUN_00652660`, `FUN_0063D300`). |
| I3 | The effects table (`default_artifacts.cpp`) as data, and the hero's statistics from it: attack, defense, damage, hit points, speed, shots, spell points, luck, morale, magic resistance - on the screens and in battle (the 🟡 "artifacts' terms" of SKILLS_PLAN K1 / K2) | ⬜ | |
| I4 | Effects on the map: movement on land and sea, terrain, sight, income, creature growth, skill bonuses (Nobility, Summoning, Estates ...), spells the hero knows while holding a tome | ⬜ | |
| I5 | Staffs and the magic items: spell cost (Mage's Staff, Staff of Power, Staff of Enchantment, Staff of Summoning), spell power (Staff of Death, Staff of the Witch King ..), healing (Caduceus), cast once in combat | ⬜ | |
| I6 | Wands and casting staffs in battle: spell charges (start points, regain a round), casting them from the hero's turn, which spell each holds | ⬜ | |
| I7 | Potions on the map: drinking one from the army screen (healing, mana, restoration, endurance, luck, mirth ...) and what it lasts for | ⬜ | |
| I8 | Potions in battle: a hero drinking or throwing one (`t_potion_missile_spell`), creatures carrying potions | ⬜ | |
| I9 | Sets and fragments: combined artifacts and what wearing a whole set gives, the 30 fragments | ✅ | Confirmed by the user 2026-10-17. 2026-10-17 at the user's request, ahead of order (ARTIFACTS.md 4f). Traced: the 248 artifact numbers (34 were missing in the engine, added), the never-random list with each divine artifact before its parts, the Legion pieces' t_fragment (Statue of Legion, 4) - and no code anywhere that joins parts. The Gathering Storm parts and the six divine artifacts have no map model and no icon (unused data; no map holds them). Built as a **deliberate addition**: one hero holding all the parts gets the whole (after visits, spoils, army-screen drops) with a message; checked headlessly (Legion -> Statue of Legion). 🟡 The set bonuses (t_combined_effect, type 0x3B: the Archmage's set ..) belong with the effects, I3 on. |
| I10 | The rest of the ways artifacts move: a beaten hero's artifacts to the winner, battle booty dragged onto a portrait, a dismissed / dead hero, artifacts in saves | ⬜ | |
