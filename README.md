<p align="center">
  <img src="images/icon.png" width="128" alt="homm4engine icon">
</p>

<h1 align="center">homm4engine</h1>

<p align="center">
  An open-source engine that plays <b>Heroes of Might and Magic IV</b> - with your own copy of the game.<br>
  Faithful to the original, rebuilt for modern Windows: GPU rendering, 1080p and 1440p, crash reports and in-game feedback.
</p>

<p align="center">
  <b>Version 0.3.21</b> · release candidate 0.3.22 in testing · Windows 64-bit · GPLv3
</p>

![The adventure map at 1920x1080](images/adventure-map.jpg)

*The adventure map at 1920x1080 ("A Land without a King"): the hero's planned path, the wider map view and the panel from
the widescreen layouts.*

---

## What it is

homm4engine is a new engine for Heroes of Might and Magic IV (Complete: The Gathering Storm and Winds of War, version 3.0).
It reads the original game's data - maps, art, music, video, campaigns and saves - from an installation you own, and plays
them with the original rules.

The rules come from careful study of how the original `heroes4.exe` behaves: every system is traced, written down and
then rebuilt and tested against it. Where the engine deliberately does something differently from the original (a few
readability and comfort changes), it says so.

The engine contains **none of the game's files**. You need your own copy of Heroes of Might and Magic IV - for example the
[GOG edition](https://www.gog.com/game/heroes_of_might_and_magic_4_complete).

## Features

**The whole game**
- Adventure map: movement, pathfinding, fog of war, both map levels, ships, gates, portals, the Window of the Magi,
  every adventure object, guards and patrolling monsters, mines, dwellings, creature banks, graves of fallen heroes.
- Towns for all six factions: building, recruiting with daily growth, the mage guild, the tavern, the marketplace,
  caravans, garrisons with heroes, prisons.
- Battles: the full tactical combat - creature abilities, morale and luck, hero fighters, sieges, every combat spell,
  Quick Combat, and a combat speed slider with faster settings than the original.
- Heroes: experience and levels, all skills, every spell on the map and in battle, artifacts, staffs and potions.
- Map scripting, quests, victory and loss conditions, timed events, month-of-the-creature weeks, the grail.
- The campaigns and the tutorial, with their cut scenes, prologues and epilogues.
- Computer players on every difficulty level, and hot-seat games between people at one computer.
- The Quest Log, the Thieves Guild, trading with allies, Replay Turn, the high scores and the cheat box.
- Saving and loading, turn autosaves, and **loading your saved games from the original Heroes IV** (`.h4s`).

**Made for today**
- A GPU renderer (OpenGL) with smooth scrolling and animation.
- Screen sizes: 800x600, 1024x768, 1280x1024, 1920x1080 and 2560x1440 (the larger screens use the community's widescreen
  layouts; 3840x2160 shows the 1920x1080 view scaled up).
- In-game **Send Feedback** (a note with a screenshot, the game and the log, straight to the developer) and optional
  crash reports.
- An installer that takes your GOG offline installer and sets up the game and the engine side by side - the original
  `heroes4.exe` and campaign editor stay as they were.

<table>
  <tr>
    <td><img src="images/battle.jpg" alt="A battle at 1920x1080"></td>
    <td><img src="images/town-chaos.jpg" alt="The Asylum town screen"></td>
  </tr>
  <tr>
    <td align="center"><i>A battle on snow, at 1920x1080</i></td>
    <td align="center"><i>A Chaos town (Asylum) with every building</i></td>
  </tr>
</table>

## Getting it

The releases are currently shared **with testers only**. Download the latest release's
`homm4engine-<version>-win64.zip` from the [Releases](../../releases) page, then:

1. Unzip it into your Heroes of Might and Magic IV folder - the one that holds `Data`, `Maps` and `heroes4.exe` (a GOG copy
   is often in `C:\GOG Games\Heroes of Might and Magic 4`). Nothing of the original game is replaced.
2. Start `homm4engine.exe`.

If the game folder is under `C:\Program Files`, Windows may not let the engine save there: copy the whole folder somewhere
you can write to (your Documents, for example).

**Where things are kept**
- Saved games and turn autosaves: the `save` folder beside `homm4engine.exe`.
- Settings: `%APPDATA%\homm4engine\homm4engine.cfg` - delete it to go back to the defaults.
- Your original Heroes IV saves (from the game's `games` folder) are listed in the Load window next to the engine's own.

**The installer and updates** - the installer (which unpacks the game from GOG's offline installer and fetches the
engine) and the automatic updater arrive with the public release. Until then, install each new version from its zip.

**Feedback** - System Menu (or the battle's Options) > **Send Feedback**. Please use it for anything that looks or plays
wrong.

## Status and roadmap

The game is playable from start to finish: scenarios, campaigns, battles, towns and saves. The work now is the first
release candidate and the computer players.

| | |
|---|---|
| **Release 0.3.22** | The release candidate: the full test suite (1,400+ automated cases), long soak runs over eight maps, in-game checks by testers, then the public release with the installer and updater. |
| **Computer players** | Built to play as the original's do, then improved: smarter recruiting, trades, defending towns. Long simulated games and a log of every decision come next. |
| **Saving in battle** | Saving and loading in the middle of a battle, as the original allows. |
| **Export to Heroes IV** | Writing an engine game back as an original `.h4s` save. |
| **Modding** | New creatures, spells and artifacts from data files, without rebuilding the engine. |

## Credits

**The original game** - Heroes of Might and Magic IV was made by New World Computing and published by The 3DO Company;
the rights now belong to Ubisoft. Heroes of Might and Magic is a trademark of Ubisoft. This project is not affiliated with
or endorsed by Ubisoft or 3DO, and distributes none of their files. Please buy the game.

**Projects this engine is built on**
- [engine4heroes](https://github.com/ihhub/engine4heroes) by ihhub and its contributors (GPLv3) - the engine this one is a
  fork of: its foundations for reading the game's archives, images and maps made all of this possible.
- The Heroes IV community's **3.0 patch** and its widescreen layouts (`res_mod.h4r`), which the engine uses for its
  1920x1080 and 2560x1440 screens.
- The community **Equilibris** mod, studied as a reference for the original's behaviour.

**Libraries in the release** (each under its own licence, included in the `licenses` folder)
- [SDL3](https://www.libsdl.org), [SDL3_image](https://github.com/libsdl-org/SDL_image) and
  [SDL3_mixer](https://github.com/libsdl-org/SDL_mixer) - window, input, rendering, images and sound.
- The codecs that come with them: libpng, libtiff, libwebp, libavif (with aom and dav1d), libogg and libvorbis, Opus and
  opusfile, WavPack, libxmp and Game_Music_Emu.
- [FFmpeg](https://ffmpeg.org) (LGPL build) - plays the original cut scenes.
- [zlib](https://zlib.net) - the game's compressed archives.

**Tools used to make it**
- [Claude Code](https://claude.com/claude-code) by Anthropic - the AI coding assistant this engine was developed with.
- [Ghidra](https://ghidra-sre.org) (NSA) - studying how the original `heroes4.exe` behaves.
- [Debugging Tools for Windows](https://learn.microsoft.com/windows-hardware/drivers/debugger/) (cdb) - watching the
  original game and campaign editor run.
- H4RExplorer and [ILSpy](https://github.com/icsharpcode/ILSpy) - looking inside the game's archives.
- [Visual Studio 2022](https://visualstudio.microsoft.com) Build Tools (MSVC) - building the engine and the updater.
- [Inno Setup](https://jrsoftware.org/isinfo.php) - the installer; [innoextract](https://constexpr.org/innoextract/) by
  Daniel Scharrer - unpacking GOG's installer.
- [Sentry](https://sentry.io) and sentry-cli - crash reports and in-game feedback.
- [Git](https://git-scm.com), [GitHub](https://github.com) and the [GitHub CLI](https://cli.github.com); Python for the
  test-map generators; PowerShell for the test runner and the release scripts.

## Licence

homm4engine is free software under the [GNU General Public License, version 3](LICENSE), like engine4heroes. The source code
of each release is published with it as a source zip.
