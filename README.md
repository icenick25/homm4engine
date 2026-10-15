# HoMM IV Open Engine Workspace

This workspace holds an open-source engine that runs Heroes of Might and Magic IV
data files. It is a fork of the GPLv3
[`engine4heroes`](https://github.com/ihhub/engine4heroes) project, extended with
behavior verified against the original `heroes4.exe` through reverse engineering.
Decompiler output is used as research evidence only, never as source.

![The engine running "A Land without a King" at 1280x1024](docs/images/adventure-map.jpg)

*Version 0.1.5 at 1280x1024 on "A Land without a King", with the hero selected and a
path planned. Captured with `--shot-map` using user-owned game data.*

## Goals

1. Reach behavioral compatibility with Heroes IV Complete 3.0 WoW.
2. Load game data from a user-owned installation; never redistribute Ubisoft/3DO assets.
3. Decouple logical UI layout from render resolution and support 1080p, 1440p, 4K,
   ultrawide, window resizing, and UI scaling.
4. Move rules, creatures, spells, objects, and AI parameters into documented,
   versioned data definitions.
5. Add new creatures and improved AI without breaking original campaigns or saves.

## Current state (version 0.1.5, 2026-09-25)

The engine builds, starts, and runs a single-hero adventure map on original
scenarios. It is **not yet a playable game**: combat, the rules around a turn
(income, growth, levelling), AI opponents, and full save restoration are missing.

### Working

- **Build and runtime.** MSVC 2022 x64 Release/Debug builds of the fork
  (`homm4engine.exe`); the startup crashes from the upstream 0.0.1 build are fixed.
- **Assets.** H4R archives, H4D layers/images/animations, tables, `.h4c` scenario
  maps, terrain rasterisation with patches and vertex lighting, roads, object and
  actor (hero) models including expansion heroes.
- **Menus.** Main menu, the New Scenario list with column filters, the scenario
  setup screen, the Options dialog, and the Load/Save game dialogs.
- **Adventure map.** Scrolling and smooth panning, follow camera, pathfinding with
  path arrows, movement points (daily allowance, red arrows, stopping on the last
  affordable step), day/turn end with the day scroll and hourglass, player flags,
  the selected-army ring, the army list and army info panel.
- **Map objects.** Resource pickups, mines and generators, chests, campfires,
  artifacts, hero boosters, town capture, message dialogs, pickup sounds.
- **Town screen.** Opened from the map: faction backdrops and menus. Building and
  recruiting do not work yet.
- **Audio.** Terrain music with crossfades and ambient sounds.
- **Saves.** The `.h4s` envelope (see [docs/H4S_SAVE_FORMAT.md](docs/H4S_SAVE_FORMAT.md)),
  autosave rotation, and manual slots. Engine saves store only the map, seed, turn,
  and hero position. Original saves are validated but cannot be restored yet.
- **Diagnostics.** Command-line tools for inspecting resources and maps and for
  headless rendering (`--list-resources`, `--dump-layers`, `--dump-table`,
  `--dump-animation`, `--parse-map`, `--render-terrain16`, `--shot-map`, and others;
  see `main()` in `src/engine4heroes/game/engine4heroes.cpp`).

### Not started

- Combat (the tactical battle screen and rules).
- Town economy: building, recruiting, weekly creature growth, daily income.
- Hero progression: experience, levels, skill effects, spells, artifact bonuses.
- Multiple players, AI opponents, map scripting/events, victory and loss conditions.
- Campaigns and multiplayer.
- Resolution-independent layout (roadmap M2). The UI still uses the original
  800x600, 1024x768, and 1280x1024 layouts.
- Automated tests beyond the built-in self-tests (`--save-self-test`,
  `--terrain-raster-self-test`).

## Building

Requirements: Visual Studio 2022 Build Tools (MSVC v143) and the SDL3 packages
(SDL3, SDL3_mixer, SDL3_image) in `VisualStudio/packages/sdl3`. Fetch them with
`tools\fetch-sdl3-packages.ps1`. It takes zlib from the upstream dependency bundle
that `script\windows\install_packages.bat` downloads, so run that script first.

The cut scenes of the original game (Bink videos in `movies.h4r`) are decoded with FFmpeg (an LGPL shared build:
libavformat, libavcodec, libavutil, libswscale, libswresample) in `VisualStudio/packages/ffmpeg`. Fetch it with
`tools\fetch-ffmpeg-packages.ps1`; the build copies its DLLs next to the exe too.

```text
tools\build-upstream-release.cmd   -> upstream\engine4heroes-master\build\x64\Release-SDL3\homm4engine.exe
tools\build-upstream-debug.cmd     -> Debug build
```

The build copies the SDL3 DLLs next to the exe; copy them into the runtime folder too.

The runtime folder is `local/patched-runtime/`. Its `DATA` and `MAPS` entries are
links to the sibling `original game files` directory. Copy each new build there
(the previous exe is kept as `homm4engine-<version>-<label>.exe`) and launch it
from that folder.

See [docs/ROADMAP.md](docs/ROADMAP.md) for milestones,
[docs/LAUNCH_BASELINE.md](docs/LAUNCH_BASELINE.md) for the verified runtime state,
and [docs/CLEAN_ROOM.md](docs/CLEAN_ROOM.md) for the source/asset boundary.

## Directory contract

```text
upstream/       engine4heroes fork (GPLv3) - the engine source
docs/           specifications and verified behavior notes
tools/          build scripts and independently authored inspection tools
local/          ignored: runtime, reverse-engineering notes, Ghidra project, dumps
build/          ignored build output
```

Reverse-engineering findings about the original game are kept in
`local/h4-modding-reference/` (ADVENTURE_MAP, UI, TOWN_SCREEN, SKILLS,
MAP_SCRIPTING, COMBAT, AI). They are not committed.

Do not copy `heroes4.exe`, H4R/H4D archives, maps, music, video, or extracted artwork
into commits. Developers configure a local game path and the engine reads assets at
runtime.

The recommended local layout is:

```text
homm4engine/
├── open-engine/          this repository
└── original game files/ user-owned Data and maps directories
```

## Next milestones

1. One complete turn loop: daily resource income, weekly creature growth, and
   building and recruiting in towns.
2. A minimal combat slice: the battle screen, creature stacks, movement, melee and
   ranged attacks, and results written back to the adventure map.
3. Save/load that restores the full engine game state.
