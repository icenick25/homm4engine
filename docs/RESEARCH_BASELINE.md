# Verified research baseline

Target binary: Heroes IV Complete, 3.0 WoW, 32-bit x86.

- SHA-256 of analyzed `heroes4.exe`:
  `04AB08DD8E8E1430B88331E7B2C6E3DC1ED450837BA285CE76FE5F752B7F907E`
- Automated Ghidra export: 46,052 detected functions, all exported to C-like
  pseudocode. Function boundaries, types, names, and semantics remain hypotheses.
- Resolution module: 44 detected functions; analyzed module SHA-256
  `7652104D88ED931CC454344641C9BAF1A962F1F446A64A2BB77EE42EC2AA3F58`.
- Existing native layouts include 1920x1080, 2560x1080, and 3840x1080, but not
  2560x1440 or 3840x2160.
- Observed H4R version 5 begins with `48 34 52 05` and a little-endian directory
  offset. The tested resolution archive contained 85 GZIP entries and survived a
  pack/extract round trip with identical payload hashes.

The full decompiler projects and proprietary samples remain outside this open-source
workspace. Use them only to answer a narrowly scoped compatibility question.
