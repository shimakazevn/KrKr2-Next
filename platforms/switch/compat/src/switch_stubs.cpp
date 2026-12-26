// Switch profile stubs for archive/image extras not needed by Maitetsu DAT:
// unrar, 7zip and libgdiplus are satisfied at link level here; the actual
// plugin/loader call sites are stubbed in their own CMake/source selection.
// Keeping one translation unit gives the imported stub targets a real archive.
extern "C" int krkr_switch_stubs_anchor() { return 0; }
