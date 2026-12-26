// psdfile stub for the first Switch engine build: PSD storage is not needed
// to boot Maitetsu from DAT, and psdparse needs Boost.Spirit/Phoenix.
// Registering the PSD name keeps plugin linking deterministic.
#define NCB_MODULE_NAME TJS_W("psdfile.dll")
#include "ncbind.hpp"

namespace {
struct PSD {
    PSD() = default;
};
} // namespace

NCB_REGISTER_CLASS(PSD) { Constructor(); }
