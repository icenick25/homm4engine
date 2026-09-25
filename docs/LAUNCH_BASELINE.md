# Launch baseline

Date: 2026-09-10

## Runtime layout

The released Windows x64 SDL2 build is staged in `local/runtime`. `DATA` and `MAPS`
there are NTFS directory junctions to the sibling `original game files` directory;
the owned assets are not copied into or tracked by the repository.

## Verified

- `engine4heroes.exe` starts with `local/runtime` as its working directory.
- The process initially remains alive and Windows reports its window as responsive.
- A main window is created with title `engine4heroes engine, version: 0.0.1`.
- Startup did not create an immediately visible log or crash file.

## Failed

- The build subsequently terminates with a Windows write access violation.
- The shown instruction and destination addresses are identical, which is consistent
  with an invalid pointer/code path but is not enough to identify a source line.
- Upstream menu code supports only 800x600, 1024x768, and 1280x1024. Its unsupported
  resolution branch returns an invalid resource ID in release builds; this is a likely
  crash trigger that must be verified with a debug build.
- This `0.0.1` codebase is not a playable engine. The current New Game, Load Game,
  Options, and Multiplayer branches only play a button sound; they do not open another
  screen or start gameplay.

## 2026-09-10 diagnostic result

- Installed MSVC 2022 Build Tools and the project's hash-verified SDL dependency bundle.
- Built upstream successfully in x64 Debug and Release configurations.
- Captured the access violation with Microsoft Sysinternals ProcDump and PDB symbols.
- The fault is an attempted execution through an invalid heap address on the
  SDL2_mixer worker/callback stack.
- Temporarily disabling asynchronous main-menu music removes the reproduced crash:
  both patched Debug and Release builds stayed responsive for at least 15 seconds.
- Added a defensive logical-resolution clamp because menu resources currently exist
  only for 800x600, 1024x768, and 1280x1024.

The patched test executable is `local/patched-runtime/engine4heroes.exe`. Main-menu
music is intentionally disabled until its SDL_mixer callback lifetime is fixed.

## Still to verify interactively

- Main-menu rendering and input.
- New Game -> Scenario map enumeration.
- Loading one scenario.
- Adventure-map rendering, selection, movement, and end turn.
- Entering a town and initiating one combat encounter.
- Saving, loading, and clean exit.

Native-app UI automation and the source build toolchain were unavailable in this
Codex session. The binary must not be represented as playable or stable.
