# Saving and loading games: what's left to build

Started 2026-10-17 at the user's request (the follow-up of MAP_SCRIPTING_PLAN M11). Same rules as the other plans: one item at a
time, built, tested headlessly where possible, deployed to `local/patched-runtime`, and **checked by the user in the game before the
next one starts**. Status: ⬜ to do · 🔧 built, waiting for the user's check · ✅ confirmed · ⏸ parked.

## What exists already

- `save_manager.h/.cpp` (GameSave): the `.h4s` envelope the original uses (gzip, `H4_SAVE_GAME\0`, version 58), the engine's own
  payload tagged `E4OE` after it, manual slots `<name>.h4s`, `Autosave This Turn.h4s` / `Autosave Last Turn.h4s`, the save / load
  dialog (`showSavedGameDialog`), original saves validated (their object graph kept as bytes, not read).
- The Game Menu's Save writes only the map seed, the hero's tile and the level (`ADV1`); Load says "restoring its game state is not
  supported yet".

## How a game is kept (the design)

The whole game lives in the adventure screen's outer loop (`showAdventureMap`): the map (`H4Map::MapData`), the `Kingdom`, and the
played army's tile, facing, level and view centre. The map's terrain, vertices and header never change in play, so a save keeps:
the map file's path, the game seed and the setup (each player's alignment, human or computer, team; the difficulty) - enough to
parse the map again exactly as it started - and then every part of the map that play changes (objects, armies, heroes, ships, the
map's four event lists) and the whole Kingdom, written field by field. Loading parses the map again with that seed and setup, puts
the saved parts over it and enters the screen where it was left.

Each struct has one `visit( archive, value )` listing its fields, used both to write and to read (game_save_state.h for the map's
types, game_adventuremap.cpp for the Kingdom's), so a field is added in one place. **A new field that play changes must be added to
its visit, or saves lose it** - the round-trip check (S1) catches what a save does not bring back.

## Items

| # | Item | Status | Notes |
|---|---|---|---|
| S1 | **Save and load the whole game** in the engine's format: the map's file, seed and setup, its changing parts and the Kingdom (with all the scripts' state: variables, removed events, quests' bits, the objects' events, M10's game-over state), the played army's place; the Game Menu's Save writes it, Load (the Game Menu's and the main menu's) restores it and the game goes on | ⬜ | Payload `GAM1`; a headless round trip (`--save-roundtrip <map> [<seed>]`: start, save, load, save again, compare). |
| S2 | **The turn autosaves** (`Autosave This Turn` / `Last Turn`) with the whole game, and loading them | ⬜ | |
| S3 | Original heroes4.exe saves (its serialized object graph) | ⏸ | A reverse-engineering project of its own. |

## S3 survey: what an original .h4s holds (2026-10-17)

Measured on "Autosave This Turn" (Split Personalities, 415,526 bytes after the outer gzip) against its .h4c, with the writer
FUN_004D2190 (the reader is FUN_004D44A0). Every write goes through the stream's vtable +0x1C (buffer, size).

| Bytes | Section (writer) | Readable now? |
|---|---|---|
| 0 - ~1.4 K | Header (FUN_006B2400): `H4_SAVE_GAME\0`, version, map path, name, size 0x4C, levels, seed, difficulty, description, win/lose texts | Yes: plain strings and ints |
| ~1.4 K - ~81.4 K | Terrain + heights, 6 bytes a tile over levels/rows (map +0xA70/+0xA7C/+0xA88) | Yes: the .h4c's block byte for byte (map offset - 151,645), parsable with our terrain reader |
| ~81.9 K - ~114 K | Players (count, then FUN_007E21E0 each): name, "Player"/"Computer", resources, and two inner gzip blobs per player (2,000-byte chunks -> 6,654 bytes; 8,000-byte chunks -> 73,735 bytes, likely the explored/visible tile maps) | Blobs decompress (raw deflate after a 16-byte prefix: id, 2, chunk size, packed size); their fields still to trace |
| ~114 K - ~120 K | Map-wide events and their scripts (rem_event, message texts) | Mostly: same script byte format as the .h4c (MAP_SCRIPTING.md) plus fired/state flags to trace |
| ~120 K - ~336 K | Objects: count, then FUN_004D35F0 per object -> its class's vtable +0xE8 (type name, model name like `trees.Grass.Oak 6`, then class-specific state; heroes with their bios ~278 K) | Names and types yes; each class's state needs its own +0xE8 traced (towns, heroes, armies, mines, dwellings ...) |
| ~336 K - end | 92 small inner gzip records (200-byte chunks), each naming an object model (`castle.Stronghold`, `mine.Sawmill`) - likely each player's remembered view of objects under fog (FUN_004D3760's list at +0x14C) | Decompress yes; meaning unconfirmed |

Between players and objects the writer also calls FUN_004E1B90, FUN_004DCC60 (+0x9DC list), FUN_004DE900 (+0x360), FUN_004DEAF0 (+0x32C),
FUN_004DFC40 (+0x568), FUN_0059F1E0, FUN_00857FC0, FUN_004E0490 (bitsets), FUN_004E2460 (+0x650/+0x3A0/+0x680), FUN_00480DA0, FUN_005482D0,
FUN_0085E9B0 x2, FUN_00816A10 x2 - small kingdom/calendar/event-state tables still to label. After the objects: FUN_004E5300 (+0x39C, +0x8C),
FUN_004FB690, +0x208, FUN_0080DEA0, +0x9B4 standard victory, +0xAF4/+0xB08 hold condition, +0x5F4/+0xDC, a loop at +0x3B8, +0x9F8/+0x9FC.

Coverage: about a fifth of an autosave (header + terrain, ~82 KB of 415 KB) reads fully today; the object names and event texts are
readable but their state is not; the remaining ~60 % is per-class object state, player data and the inner blobs, which need each
writer traced. The 9.5 MB "War of the Lords" save has the same shape with 2,756 inner gzip records.
