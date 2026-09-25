# Launch baseline

## Current baseline: version 0.1.5 (2026-09-25)

### Runtime layout

The Release build is copied into `local/patched-runtime/` as `homm4engine.exe` (with
its `.pdb`) and launched from that folder. `DATA` and `MAPS` there are links to the
sibling `original game files` directory. The owned assets are not copied into the
repository or tracked by it. Earlier builds are kept alongside as
`homm4engine-<version>-<label>.exe` for regression comparison.

Settings are read from `%APPDATA%\homm4engine\homm4engine.cfg`. Under Git Bash
(`HOME` set) the engine reads `%USERPROFILE%\.homm4engine\homm4engine.cfg` instead,
so run anything that depends on settings from PowerShell or cmd.

### Verified in play-testing

- Startup, main menu rendering, input, and main-menu music. The SDL_mixer crash
  from the 0.0.1 build no longer occurs.
- New Scenario list, column filters, scenario setup screen, and Options dialog.
- Loading a scenario and rendering its adventure map: terrain, roads, objects,
  heroes (including expansion hero models), flags, and animations.
- Selecting and moving a hero: path arrows, movement points, the daily movement
  limit, and ending the day (day scroll, hourglass).
- Visiting objects: resources, mines, chests, campfires, artifacts, hero boosters,
  message dialogs, and town capture.
- Entering a town: the faction backdrop and menus are shown.
- Save and Load dialogs, manual saves, and autosave rotation (engine saves only).
- Terrain music transitions and ambient sounds.

### Headless checks

Run these from `local/patched-runtime/`:

- `--save-self-test` and `--terrain-raster-self-test` run the built-in self-tests.
- `--check-actors` loads every hero/actor model.
- `--preview-options-dialog` renders the Options dialog to a bitmap.
- `--shot-map "MAPS\<map>.h4c" walk:<row>,<col>:<clickMs> <out.bmp>` simulates a
  hero walk in 20 ms steps and saves a screenshot. The map path needs the `MAPS\`
  prefix, and the command works when launched from PowerShell.

### Known gaps

- There is no combat. Encounters that should start a battle do not.
- Towns cannot build or recruit. There is no daily income or weekly growth.
- There is only one human-controlled hero. There are no AI players, and victory and
  loss conditions are not checked.
- Engine saves restore only the map, seed, turn, and hero position. Original `.h4s`
  saves pass envelope validation but cannot be loaded into a game.
- The UI only supports the 800x600, 1024x768, and 1280x1024 layouts. Other sizes
  are clamped to the nearest supported layout.

The build must not be described as playable. It is an adventure-map vertical slice.

## History

### 2026-09-10: initial launch of the upstream build

The released Windows x64 SDL2 build of upstream `engine4heroes` 0.0.1 was staged in
`local/runtime`.

- The main window was created (`engine4heroes engine, version: 0.0.1`), but the
  process then terminated with a write access violation.
- Upstream menu code supported only 800x600, 1024x768, and 1280x1024. The branch for
  unsupported resolutions returned an invalid resource ID in release builds.
- New Game, Load Game, Options, and Multiplayer only played a button sound.

Diagnosis the same day:

- MSVC 2022 Build Tools and the project's hash-verified SDL dependency bundle were
  installed, and upstream built in x64 Debug and Release.
- ProcDump with PDB symbols showed that the fault was an attempt to execute an
  invalid heap address on the SDL2_mixer worker/callback stack.
- Disabling asynchronous main-menu music removed the crash, and a clamp to the
  supported logical resolutions was added. Music was later restored once the
  callback lifetime was fixed.
