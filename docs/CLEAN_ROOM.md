# Legal and clean-room boundary

The engine code is open source; the original game content is not.

## Allowed in the repository

- GPL-compatible engine source and original contributions.
- Independently written file-format readers and specifications.
- Small synthetic test fixtures created for this project.
- Names, constants, and behavioral descriptions needed for compatibility.
- Tests that require the developer to supply a local game installation.

## Local only

- Original executables and DLLs.
- Original archives, maps, campaigns, saves, artwork, sound, music, and video.
- Bulk decompiler output and extracted proprietary resources.
- Ghidra databases made from the original executable.

Decompiler output is evidence used to describe behavior. New engine code should be
human-written and organized around documented interfaces, tests, and observed input/
output behavior. Do not paste large recovered functions or original binary data into
the open-source tree.

The engine should fail with a clear message when a game-data path is missing and
should never download proprietary assets automatically.
