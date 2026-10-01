# Town screen: what's left to fix and build

This is the working list for finishing the town screen. Each item is done one at a time, built,
deployed to `local/patched-runtime`, and **checked by the user in the game before the next one
starts**. Findings about heroes4.exe go into `local/h4-modding-reference/TOWN_SCREEN.md` (or `UI.md`)
as they are found.

Status: ⬜ to do · 🔧 built, waiting for the user's check · ✅ confirmed by the user

## A. Fixes to what already exists

| # | Item | Status | Notes |
|---|---|---|---|
| A1 | Creature preview position (recruit / castle / army / split boxes) | ✅ | Second try. The combat sequences' offset was applied with the wrong sign. Now each figure goes at its slot centre plus half its walk height minus 48 px (`FUN_006058F0`). That matches the original's bone dragon and sprites. |
| A1b | Translucent combat images (the sprites' rainbow wings draw dark red) | ⬜ | Seen in the recruit preview; it probably shows in combat too. |
| A2 | Button animations on every scrolling element of the UI | ✅ | heroes4.exe's scroll bar has only Released and Pressed arrows (`FUN_0083CAA0`), with no hover look. Every scroll bar and slider now shows Pressed while an arrow is held. The marketplace slider was the one that didn't. |
| A3 | Clicking a town in the town list must not scroll the list | ✅ | The screen reopened for the clicked town scrolled the list to put that town on the bottom row (or back to the top). `TownContext::townListOffset` now carries the scroll position from town to town; it is used whenever the shown town is in view. |
| A4 | Creatures grow once a week, on day 1 (Monday) | ✅ | **Deliberate improvement:** heroes4.exe adds weekly/7 every day (`FUN_00899960`, TOWN_SCREEN.md 4e). The engine adds the whole week on day 1 instead. |
| A5 | "The prison cells are empty." message when the prison holds nobody | ✅ | `FUN_008A68C0` shows `town_prison_no_prisoners.misc` and closes when nobody is held. Towns hold no prisoners in the engine yet, so the message always shows. |
| A6 | Build Ship: hide the entry without a shipyard; show "There is no place to anchor a new ship." when no water is free next to the town | ✅ | Fully working now (`FUN_008B8F10`). The menu entry and the shipyard click appear only with the shipyard built. The messages cover: enemy town, no water within 3 tiles, can't afford 1000 gold + 10 wood. The question with the price, the ship launched in the town's faction, then "You have built a new ship.". |
| A7 | Choose Governor: "There are no candidates for governor in town right now." when no hero there has Nobility (`town.no_lords`) | ⬜ | The governor's ring is hidden for now (a deliberate choice, 2026-09-27); decide whether to bring it back. |

## B. Missing features

| # | Item | Status | Notes |
|---|---|---|---|
| B1 | Right click on every town UI element that has one in the original | ⬜ | Includes the dwelling rings' growth popup ("Weekly Vampire Growth": base growth + Festival of Life + ... = per week), the buildings' one-line help ("Torture Chamber / Generates Imps."), the army rings, materials, buttons. Trace the handlers in `town_window.cpp`. |
| B2 | Tavern: Hire Heroes (class wheel, Male / Female, the hero's biography, price 1500) | ⬜ | Reuse `showHireHeroDialog`; hiring puts the hero in the town. |
| B3 | Equipment shops: Armory / Blacksmith / Arsenal (each faction names its own) | ⬜ | Reuse `showBlacksmithDialog`; per-faction stock from the game code. |
| B4 | Unique faction buildings | ⬜ | Undead Transformer (Necropolis), Mana Vortex, Battle Academy, the Asylum's prison, Stronghold's buildings, Preserve's, Academy's, Haven's... One sub-item per building once the list is traced. |
| B5 | The right panel shows the selected stack's statistics | ⬜ | "16 orcs": the icons for health, damage, hit points, spell points, and so on. |

## C. Later

- Caravans (create / view / manage).
- The governor's ring and Nobility growth, if A7 brings governors back.
- The mage guild at 800x600.
