# Roadmap

## M0 — Reproducible baseline

- Import a pinned `engine4heroes` revision and retain its GPLv3 notices.
- Add Windows build presets and a dependency lock.
- Add `game_data_path` configuration with validation and no asset copying.
- Run the current engine and document which menus, maps, combat systems, and saves work.
- Add smoke tests for archive loading and startup without a renderer.

Exit criterion: a fresh checkout builds, detects a user-owned installation, and
reaches the same screen on two machines.

## M1 — Asset and format compatibility

- Turn the observed H4R v5 layout into a tested C++ reader.
- Decode H4D layers: images, palettes, control rectangles, anchors, and hit regions.
- Inventory map/campaign/save formats and version differences.
- Use synthetic fixtures plus hashes/metadata from local assets in tests.

Exit criterion: data is parsed without relying on original executable code and
format round trips preserve unknown fields.

## M2 — Resolution-independent rendering

- Separate logical coordinates, world viewport, UI scale, and framebuffer size.
- Anchor panels and hit regions instead of selecting resolution-named layouts.
- Support window resize, fullscreen, DPI scaling, 16:9, ultrawide, and letterboxing.
- Add screenshot/golden-layout tests at 1920x1080, 2560x1440, and 3840x2160.

Exit criterion: adventure, town, combat, dialogs, minimap, and mouse mapping work at
all three target resolutions without resolution-specific binary patches.

## M3 — Original campaign compatibility

- Implement adventure-map movement, fog, events, towns, quests, combat, spells,
  skills, economy, AI turns, campaign state, and save/load in vertical slices.
- Compare deterministic scenarios with recordings from the original game.
- Version original quirks separately from optional bug fixes.

Exit criterion: representative original scenarios complete with matching rules and
stable saves.

## M4 — Modding platform

- Define schema-versioned data files for creatures, abilities, spells, artifacts,
  objects, factions, AI weights, and localization.
- Add mod manifests, dependency ordering, conflict diagnostics, and namespaced IDs.
- Keep engine saves resilient to added content and missing optional mods.

Exit criterion: a new creature can be added without recompiling and can appear in
maps, armies, combat, AI evaluation, saves, and localization.

## M5 — Improved AI

- First reproduce legal actions and original rules.
- Add deterministic evaluation tests and replayable seeds.
- Separate strategic planning, economy, pathfinding, army composition, and tactical AI.
- Make stronger AI opt-in and difficulty-scalable; never grant hidden resources unless
  explicitly selected.

Exit criterion: benchmark maps show measurable improvement in win rate, turn time,
and decision quality without rule violations.

## Work order

Do not begin with new creatures or AI. The dependency order is formats -> deterministic
rules -> renderer/UI -> content schema -> AI. New-resolution work can proceed alongside
rules compatibility once the upstream baseline builds.
