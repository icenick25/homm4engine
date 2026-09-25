# HoMM IV Open Engine Workspace

This workspace is the starting point for an open-source engine capable of running
Heroes of Might and Magic IV data files. It is based on the GPLv3
[`engine4heroes`](https://github.com/ihhub/engine4heroes) project rather than an
attempt to turn decompiler output into source code.

## Goals

1. Reach behavioral compatibility with Heroes IV Complete 3.0 WoW.
2. Load game data from a user-owned installation; never redistribute Ubisoft/3DO assets.
3. Decouple logical UI layout from render resolution and support 1080p, 1440p, 4K,
   ultrawide, window resizing, and UI scaling.
4. Move rules, creatures, spells, objects, and AI parameters into documented,
   versioned data definitions.
5. Add new creatures and improved AI without breaking original campaigns or saves.

## Current state

- The prior reverse-engineering pass identified 46,052 functions in `heroes4.exe`.
  That output is research evidence, not compilable source.
- H4R v5 archives with GZIP payloads can be extracted and repacked losslessly.
- The existing resolution module and its resource naming hooks have been mapped.
- A Windows x64 SDL2 build of `engine4heroes` is available locally and confirms the
  project uses the desired external-asset model.
- Upstream source import is pending because GitHub downloads currently fail in the
  host's Windows TLS credential layer.
- CMake and a C/C++ compiler are not currently available on PATH.

See [docs/ROADMAP.md](docs/ROADMAP.md) for milestones and
[docs/CLEAN_ROOM.md](docs/CLEAN_ROOM.md) for the source/asset boundary.

## Directory contract

```text
upstream/       engine4heroes source (GPLv3; to be imported)
docs/           specifications and verified behavior notes
tools/          independently authored archive/inspection tools
local/          ignored local configuration and links to owned game data
build/          ignored build output
```

Do not copy `heroes4.exe`, H4R/H4D archives, maps, music, video, or extracted artwork
into commits. Developers configure a local game path and the engine reads assets at
runtime.

The recommended local layout is:

```text
homm4engine/
├── open-engine/          this repository
└── original game files/ user-owned Data and maps directories
```

## Next runnable milestone

Import upstream, install a Windows C++ toolchain with CMake, build the unmodified
engine, and launch it against a read-only copy of the owned game data. Record a
compatibility baseline before changing gameplay.
