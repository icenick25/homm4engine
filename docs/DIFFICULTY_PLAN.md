# Difficulty: what the player difficulty changes (without the AI)

Started 2026-10-17 at the user's request ("work on the difficulties of the game - without the AI part, that will come last"). Same
rules as the other plans: one item at a time, traced in heroes4.exe, built, tested headlessly where possible, deployed to
`local/patched-runtime`, and **checked by the user in the game before the next one starts**. Findings go into
`local/h4-modding-reference/AI.md` §4a (every reader of the difficulty) and the topic file of each rule.
Status: ⬜ to do · 🔧 built, waiting for the user's check · ✅ confirmed · ⏸ parked · ❔ needs details.

## What exists already

- The setup screen's difficulty (0 Novice .. 4 Champion, default Intermediate), kept on `Kingdom::playerDifficulty`, saved, and shown in
  the Scenario Information window (UI.md 2a).
- The starting materials by difficulty, human and computer (ARTIFACTS.md 3).
- Random monsters' strength x the difficulty factor (SKILLS.md 6g).
- The battle AI's difficulty rules (AI.md 3l) - AI, not part of this plan.

## How heroes4.exe uses it (AI.md 4a, traced 2026-10-17)

The difficulty is game +0x64C. Most rules use **the difficulty factor** `FUN_007F4520` = **0.6667 / 1.0 / 1.5 / 2.0 / 3.0**
(`0x00990028`):

- **Placed neutral stacks** (`t_creature` slot +0xC8, `FUN_0063E240`): at the game start every creature stack in an army with no owner
  is multiplied by the factor (at least 1). Not only random monsters - every map-placed neutral army.
- **Creature banks** (`FUN_0064AE30`): the daily growth (Per Day) x the factor.
- **The coliseum** (`FUN_0043B590`): its opponent's count x the factor.
- **Battle experience** (`FUN_007FE8A0`): a human winner's experience **/ the factor** - x1.5 on easy down to x1/3 on impossible.
- **Eluded armies** (`FUN_00546050`, `mark_eluded_armies`): experience / (factor x 4).
- **Quick Combat against neutrals** (`0x0080A618`): the neutral side's strength in the battle simulator x 1.0 / 1.3 / 1.37 / 1.44 / 1.5.
- **The score** (`FUN_0081AD30`): a table by map size and difficulty (50 .. 750).
- The save file's header carries both difficulties (the load list).

The computer players' rules (income bonus x 0.75 .. 2.0, battle AI, giving up a battle) wait for the AI.

## Items

| # | Item | Status | Notes |
|---|---|---|---|
| D1 | **Placed neutral stacks x the factor**: at the game start every unowned army's creature stacks (wandering monsters, guards held as armies) x 0.6667 / 1 / 1.5 / 2 / 3, at least one creature; trace the two other holders (`FUN_00417BA0`, `FUN_0043ECD0`) and make sure random monsters are not scaled twice | ✅ | Confirmed by the user 2026-10-17. 2026-10-17 (AI.md 4a). Traced the holders: armies, towns' garrisons, dwellings' guards, garrisons, mines, abandoned mines; the setup pass runs before the random monsters' roll, so those are scaled once (their strength). A random hero in an unowned army or town garrison makes the original set it up twice - its creatures are scaled twice. Built: `H4Map::scaleNeutralStacks` after the zero-count roll and before the random monsters, the dwellings' guards in `initializeDwellings`. Checked headlessly (`H4_TEST_DIFFICULTY`, all 115 maps): A Land without a King's 5 hydras - 3 / 5 / 7 / 15 on easy / normal / hard / impossible; Bandits of the Rifen Maze's town efreets 15 - 45; Escape from Biggun's Playground's hero armies 35 dwarves - 315 (twice; kept as the original by the user's decision, 2026-10-17). 🟡 Guards stored as 0 left alone; a random hero is a portrait with no roster keyword. |
| D2 | **Creature banks' growth x the factor** (`FUN_0064AE30`, the placement's 0-35 days and each new day) - the engine takes it as 1 | ✅ | Confirmed by the user 2026-10-17. 2026-10-17 (AI.md 4a). Traced `FUN_0064AE30`: each stack's 256ths += factor x (Per Day x days), cut towards zero - for the placement's 0-35 days and every new day. Built: `growBank` takes the difficulty (the setup's at game start, `Kingdom::playerDifficulty` each day). Checked headlessly (`H4_TEST_BANK=1 H4_TEST_DIFFICULTY`, A Land without a King, seed 777): the dwarven mines' dwarves 52 / 59 / 97 at the start on easy / normal / impossible, then 71 / 87 / 181 after 28 days (+2/3, +1, +3 a day). |
| D3 | **The coliseum's opponent x the factor** (`FUN_0043B590`): trace the value and the flag, then the count | ✅ | Confirmed by the user 2026-10-17. 2026-10-17 (AI.md 4a). Traced `FUN_0043B590`: black dragons (might) or faerie dragons (magic), (hero level + 1) x 100 / the dragon's experience value x the factor, rounded, at least 1; the picker always applies the factor. Built: the coliseum's battle now has its dragons (it opened empty before); `H4_TEST_DIFFICULTY` also works for `--play-map` without the setup screen. Checked headlessly (Bandits of the Rifen Maze, Coliseum of Magic, a level-3 hero): 1 / 1 / 2 faerie dragons on easy / normal / impossible. 🟡 The battle's reward (a level) is still C17. |
| D4 | **Battle experience / the factor** for a human winner (`FUN_007FE8A0`), + 0.5 rounding, before it is shared; the battle results window's figure | 🔧 | 2026-10-17 (AI.md 4a, COMBAT.md 26). Built: a won battle's experience / the factor + 0.5 before it goes to the hero (`applyBattleResult`). `H4_TEST_GUARDED=2,<creature>,<count>` now picks the test guard. Checked headlessly (`H4_TEST_VISIT_ALL` + `H4_TEST_GUARDED=2,47,10` + `H4_COMBAT_QUICK` + `H4_COMBAT_SHOT`, A Land without a King): 10 peasants (40) give 60 / 40 / 27 / 13 experience on easy / normal / hard / impossible. 🟡 The battle results window shows no experience figure in the engine, so there is nothing else to change; the original shares the total among the winner's heroes (`FUN_00641310`), the engine gives it to the played hero. |
| D5 | **Eluded armies' experience** (`FUN_00546050`): trace when an army counts as eluded (fleeing from a human's army - "Let Them Run"?) and give exp / (factor x 4) | ⬜ | |
| D6 | **Quick Combat against neutrals**: the neutral side's 1.0 .. 1.5 strength - needs the original's battle simulator (`FUN_008462F0`, COMBAT_PLAN C13b's quick-combat prediction), so maybe parked until that is built | ⬜ | |
| D7 | **The save / load list** shows the player and map difficulty from the save's header (`FUN_004D2190`), as the original's load screen does | ⬜ | |
| D8 | **The score**: the end-of-game score with its difficulty table (`FUN_0081AD30`, `FUN_007E4940`) and the window that shows it (`FUN_00817A20`) - with MAP_SCRIPTING_PLAN M10's high scores | ⬜ | |
| D9 | The leftovers: the unidentified tables at `0x0098EB00`, `FUN_00771030`, any reader of the difficulty through another accessor | ⬜ | |
