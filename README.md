<p align="center">
  <img src="images/icon.png" width="128" alt="homm4engine icon">
</p>

<h1 align="center">homm4engine</h1>

<p align="center">
  An open-source engine that plays <b>Heroes of Might and Magic IV</b> - with your own copy of the game.<br>
  Faithful to the original, rebuilt for modern Windows: GPU rendering, 1080p and 1440p, crash reports and in-game feedback.
</p>

<p align="center">
  <b>Version 0.4.0</b> · release candidate · Windows 64-bit · GPLv3
</p>

> [!NOTE]
> **This page describes version 0.4.0.** Its download is not out yet: the [Releases](../../releases/latest) page still has
> 0.3.23, which has none of what is marked "new in 0.4.0" below.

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

### The adventure map
- Movement and pathfinding with the path arrows, movement points and terrain costs, both map levels (surface and
  underground), ships and boarding, sea and land movement, gates, portals and the Window of the Magi tour.
- Every adventure object of the original: mines, sawmills and generators, resource piles, chests and campfires,
  artifacts, shrines and hero boosters, Huts and Eyes of the Magi, observatories, creature dwellings, creature banks,
  the Coliseum, the tavern, prisons, keymasters and quest gates, garrisons, lighthouses and shipyards.
- **Fog of war** as the original: the starfield shroud, the half-veiled explored ground, objects remembered as last seen,
  sight from heroes, towns and shroud removers, Scouting and Stealth (and an option to switch the shroud off).
- **Guards and wandering monsters**: their zones of control, attacking an army that steps next to them, walking back to
  their posts, patrols, and "the enemy turns to flee at your approach".
- **Fallen heroes**: a beaten hero leaves a grave on the map; carry it to a town to raise the hero.
- **The grail**: the Obelisk puzzle map, digging, and the grail buildings of every faction.
- The mini-map, View World, the kingdom overview, the town and army lists, the day scroll and hourglass, the month of
  the creature and the other weekly events, and right-click help and tooltips on everything on the map.
- Terrain music with crossfades, ambient sounds and the original's sound effects.

### Towns
- All six factions (Life, Order, Death, Chaos, Nature, Might) with every building, built one a day with the original
  requirements and costs.
- Recruiting, with the creatures' growth every day; the town's garrison and visiting armies, garrison heroes and the
  governor (Nobility).
- The Tavern (hiring heroes), the mage guild with its spells and libraries, the marketplace, the equipment shops, the
  shipyard and the prison.
- Each faction's own buildings: the Treasury, Seminary and University (learning skills), Skeleton Transformer, Mana
  Vortex, Creature Portal and the rest.
- **Caravans** as in the original: sending creatures from dwellings and towns, routes, arrivals and redirects, heroes
  travelling by caravan.
- Right-click help on every building, ring and button, and the "Purchase All" summary.

### Battles
- The full tactical combat: the battlefield from the map's terrain, obstacles, deployment, turn order, movement, melee
  with all its attack directions and retaliation, shooting with range and obstacle penalties.
- **Every creature ability**: breath, multi-headed and area attacks, first strike, stone gaze, vampirism, mana leech,
  terror, binding, hypnotize, teleporting, flying, regeneration, the casters and many more.
- **Heroes as fighters**: heroes fight, get hit and fall, with their combat skills, Tactics, Leadership, Luck and their
  artifacts.
- **Sieges**: walls, gates, archer towers and moats, and bridge and ship battles.
- **Every combat spell**: single-target, mass, area, field and obstacle spells, summons and raising the dead, Magic
  Mirror, Smoke, Quicksand, illusions - with their animations and sounds.
- Morale and luck, retreat and surrender, necromancy, prisoners, booty and creatures joining after the fight.
- The computer side plays its own battles and decides when to retreat or surrender.
- **Quick Combat** through the original's battle simulator, Auto Combat, and a combat speed slider with two settings
  faster than the original's.

### Heroes
- Experience and levels with the level-up choice, every skill and its effects on the map and in battle (Estates,
  Mining, Pathfinding, Scouting, Diplomacy, Charm, Summoning, Nobility, Seamanship, the magic schools ...).
- **Every spell** of the five schools, on the map and in battle, the spell book, scrolls and parchments.
- **Artifacts**: the 14 equipment slots and backpack, drag and drop between heroes and creatures, every artifact's
  effect, combined sets and fragments, staffs and wands with their charges.
- **Potions** (all 22): drunk on the map, drunk or thrown in battle.
- Morale and luck from every source: alignments, skills, artifacts, potions, buildings and map objects.

### Scenarios and campaigns
- **Map scripting**: timed, triggered, placed and continuous events, the scripts' commands and conditions, scripted
  battles, quests and their rewards, custom victory and loss conditions.
- **The campaigns** of the original, The Gathering Storm and Winds of War: the campaign window, prologues and epilogues
  with their voices, heroes carried to the next scenario and between campaigns, the campaign score.
- The **tutorial**, the cut scenes and the intro.
- The difficulty levels as the original (neutral armies, creature banks, experience), the end-of-game score and the
  high scores.

### Computer players (AI)

> [!WARNING]
> **The AI is still in development and has a lot of bugs.** Computer players may make poor or strange moves, stall,
> or behave differently from the original. Games against them are playable, but expect problems - please report what
> you see with **Send Feedback**. The problems known so far are listed under [Known issues](#known-issues).

- Computer players on every difficulty: exploring, collecting, building, recruiting, trading, fighting, taking towns,
  using spells and artifacts.
- Built first to play as the original's do, then improved: smarter recruiting and town defence on Hard and above.
- The computer's side in battle: its tactics, spells, retreat and surrender.

### Players
- **Hot seat**: several people at one computer, battles between two people included.
- Teams and allies, trading between allies, the Thieves Guild, the Quest Log and **Replay Turn** (the computers' moves of
  the last round).

### Saving
- Saving and loading the whole game, and turn autosaves (this turn and the last).
- **One save for both games** (new in 0.4.0): every save the engine writes is also an original Heroes IV `.h4s` save. Start
  a game in the engine and go on in `heroes4.exe`, or the other way round - nothing to export or convert. Single
  scenarios, long games and the original campaigns, with their towns, heroes, artifacts, quests, scripts, caravans and
  explored ground.
- **Saving in the middle of a battle** (new in 0.4.0), as the original allows: field battles, sieges, guarded mines,
  creature banks, garrisons and the computers' attacks on you. Battle saves work in both games too (see
  [Known issues](#known-issues) for what does not carry over).
- **Loading your saved games from the original Heroes IV**, campaign and battle saves included - those made by the 3.0
  version.
- When your Heroes IV is in another folder than the engine, a copy of each save goes into its `games` folder, so it is in
  the original's Load list. A save of the original's own is not overwritten by these copies.
- How it was checked: 110 games of 28 days, played by the engine on 110 different maps, were opened and saved again by
  the original `heroes4.exe` with nothing lost.

### Made for today
- A **GPU renderer** (OpenGL) with smooth scrolling and animation.
- **Screen sizes** 800x600, 1024x768, 1280x1024, 1920x1080 and 2560x1440 - the larger ones from the community's
  widescreen layouts, with longer lists on the map panel at 1440p; 3840x2160 shows the 1920x1080 view scaled up.
- Large numbers shortened (1.23M), slightly larger texts where the original's were hard to read, and other small
  comfort changes - each one listed as a deliberate difference from the original.
- **The cheat box** (Tab) with all the original's cheats, and a Cheat List on the main menu.
- In-game **Send Feedback** (a note with a screenshot, the game and the log, straight to the developer) and optional
  crash reports.
- An **installer** that takes your GOG offline installer and sets up the game and the engine side by side - the original
  `heroes4.exe` and campaign editor stay as they were - and an **updater** that installs new releases.
- Over 1,700 automated test cases that play maps, battles, spells, saves and whole games headlessly against recorded
  results.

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

## Known issues

This is a release candidate: everything below is known and being worked on. If you meet something that is not on the
list, please send it with **Send Feedback**.

**Computer players (AI)**
- The AI as a whole is new and largely untested in real games: every part of it (turns, choosing where to go, visiting
  objects, buying and building, defending towns, caravans, neutral armies, its battles, map scripts in its turn, saving
  it) is built but still waits to be checked in play. Expect odd moves.
- Computer heroes are slow to take to the sea: on water maps they may take many days to board a ship, and buying ships
  at shipyards and Summon Boat are not checked yet.
- Computer heroes do not cast spells from scrolls or use the spell charges of their artifacts on the map.
- Computer players' moves in towns (buying creatures, swapping armies between heroes and the garrison, staying home or
  leaving when a town is threatened) still need checking; heroes may hold a town too long or leave it too early.
- Victory and loss conditions that name a computer's town, hero or army are not checked yet with the computer playing
  towards them.
- The computer's battle tactics (choosing targets, spells, sieges) and the difficulty levels' effect on the AI are not
  checked yet in real games.
- Some of the AI's behaviour is still being changed on purpose (planning more carefully on higher difficulties, more
  scouts early, larger armies on big maps, re-equipping heroes), so how it plays will change between versions.

**Not in this version**
- Original Heroes IV saves load only when made by version 3.0; older saves do not load.
- No network multiplayer: Multiplayer on the main menu says "Work in progress"; hot seat works.
- Windows only, and the installer unpacks the English version of the game.
- Modding (new creatures, spells and artifacts from data files) has not started.

**Saves shared with Heroes IV**
- Quicksand, smoke clouds and binding spells that are active in a battle are not carried over when a battle save moves to
  the other game; the rest of the battle is.
- A save made during a Coliseum fight opens in Heroes IV as the game was just before the fight: the original cannot open its
  own saves made there. The engine opens them with the fight.
- Saves of campaigns that players made themselves are not supported between the two games yet; the original campaigns are
  (three of their scenarios are still untested).
- Random rolls can come out differently after moving a save to the other game.
- With the engine installed in the Heroes IV folder, both games share one `games` folder: each one's turn autosaves
  replace the other's.

**Known problems**
- At the bottom edge of the map, on raised ground, the cursor may pick the wrong tile or none (the hero and path can show
  over the empty space below the edge).
- The screenshot attached by Send Feedback can show an older picture of the map than what is on screen.
- Campaign saves shared with Heroes IV are tested automatically, but not yet tried on many real saves from players.
- Most of the game has passed its automated tests, but the full in-game check list (about 80 checks over the menus, map,
  towns, battles, campaigns and saves) is still being played through by testers.

## Getting it

Download the latest release from the [Releases](../../releases/latest) page. The release page has the full
instructions; in short:

**With the installer (GOG edition)** - you need GOG's offline installer of Heroes of Might and Magic IV Complete
(`setup_heroes_of_might_and_magic_4_complete_....exe` and its `.bin`, from your GOG library's "offline backup game
installers").

1. Start `homm4engine-<version>-setup.exe`, or drag GOG's setup exe onto it.
2. Pick a folder for the game - not under `C:\Program Files` - and GOG's setup if it was not found on its own.
3. The installer unpacks the game from GOG's installer (the original `heroes4.exe` and campaign editor stay playable) and
   downloads the engine beside it.

**From the zip (any edition)**

1. Unzip `homm4engine-<version>-win64.zip` into your Heroes of Might and Magic IV folder - the one that holds `Data`,
   `Maps` and `heroes4.exe` (a GOG copy is often in `C:\GOG Games\Heroes of Might and Magic 4`). Nothing of the original
   game is replaced.
2. Start `homm4engine.exe`.

If the game folder is under `C:\Program Files`, Windows may not let the engine save there: copy the whole folder somewhere
you can write to (your Documents, for example).

**Updates** - when a new version is out, the engine offers it on the main menu, and the updater downloads it, checks it
and puts it in place. Only the engine's own files change, never the game's, your saves or your settings. (Version 0.3.22
had updates switched off: install 0.3.23 or later once by hand.)

**Where things are kept**
- Saved games and turn autosaves: the `games` folder beside `homm4engine.exe`, named as Heroes IV's own. (Up to 0.3.24 it was
  `save`; from 0.4.0 the engine moves your saves over by itself.)
- Settings: `%APPDATA%\homm4engine\homm4engine.cfg` - delete it to go back to the defaults.
- Your original Heroes IV saves (from the game's `games` folder) are listed in the Load window next to the engine's own.

**Feedback** - System Menu (or the battle's Options) > **Send Feedback**. Please use it for anything that looks or plays
wrong.

## Status and roadmap

The game is playable from start to finish: scenarios, campaigns, battles, towns and saves. The work now is the first
release candidate and the computer players.

| | |
|---|---|
| **Release candidate** | 0.3.23 is out with the installer and the updater; 0.4.0, with the shared saves, is next. In-game checks by testers and their feedback go on. |
| **Computer players** | Built to play as the original's do, then improved: smarter recruiting, trades, defending towns. Long simulated games and a log of every decision come next. |
| **Saves** | Done in 0.4.0: one save for both games, and saving in battle. Left: the few points under [Known issues](#known-issues). |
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
