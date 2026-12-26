// layerExDraw stub for the first Switch engine build.
//
// The real general implementation needs libgdiplus (cairo/glib/pango), which
// devkitPro portlibs do not provide. Registering the same class names keeps
// Plugins.link("layerExDraw.dll") from failing at startup; drawing methods
// are intentionally absent until a software/FreeType backend replaces GDI+.
// TODO(switch): implement DrawPath/LayerExDraw on the engine bitmap API.
#define NCB_MODULE_NAME TJS_W("layerExDraw.dll")
#include "ncbind.hpp"

namespace {
struct GdiPlus {
    GdiPlus() = default;
};
struct LayerExDraw {
    LayerExDraw() = default;
};
} // namespace

NCB_REGISTER_CLASS(GdiPlus) { Constructor(); }
NCB_ATTACH_CLASS(LayerExDraw, Layer) {}
