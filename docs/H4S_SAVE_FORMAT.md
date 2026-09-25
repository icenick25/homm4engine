# H4S save support

The sample saves in `original game files/games` establish these outer-format facts:

- the file extension is `.h4s`;
- the complete file is a gzip stream;
- the expanded stream begins with the 13 bytes `H4_SAVE_GAME\0`;
- the next little-endian 32-bit value is save-format version 58 (`0x3a`);
- the original game uses `Autosave This Turn.h4s` and `Autosave Last Turn.h4s`.

The open engine follows that envelope and naming convention. Its currently understood
payload is tagged `E4OE` after the original header so it cannot be confused with an
original object graph. Original H4S files pass envelope validation and their unknown
expanded payload is retained byte-for-byte in memory. Full restoration of an original
game still depends on implementing the remaining original serialized object graph.

At the start of a new turn, `Autosave This Turn.h4s` is validated and copied atomically
to `Autosave Last Turn.h4s`, then the new current-turn snapshot is written. Manual saves
are stored as `<slot name>.h4s`.
