# Custom artwork

This directory is reserved for newly authored engine assets.
Do not place extracted Heroes IV artwork here; the game reads original assets from the user's
local installation at runtime.

The two `resource-tag-*-concept.png` files are transparent, high-resolution alternatives for
the adventure resource-value plates. They are unused concepts; the original game-art crops are
now only a fallback if either selected PNG is missing.

`resource-tag-standard-v2.png` and `resource-tag-gold-long-v2.png` are unused rollback art.
The current pair is `resource-tag-standard-v3.png` and `resource-tag-gold-long-v3.png`.
The 800×600 adventure UI loads them from `assets/ui/` next to the executable, crops and scales
them to 47×15 and 58×15, and feathers their silhouettes. The Visual Studio build copies both
v3 files to its output folder; other distributions must package them likewise.

Current UI work and handoff notes are in `open-engine/local/h4-modding-reference/UI.md`.
