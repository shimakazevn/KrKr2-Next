// JPEG XR loader stub for Switch: Maitetsu DAT does not need JXR for title
// boot; failing loudly here is better than silently returning a wrong image.
#include "tjsCommHead.h"

#include "GraphicsLoaderIntf.h"
#include "MsgIntf.h"

void TVPLoadJXR(void *, void *, tTVPGraphicSizeCallback,
                tTVPGraphicScanLineCallback, tTVPMetaInfoPushCallback,
                tTJSBinaryStream *, tjs_int, tTVPGraphicLoadMode) {
    TVPThrowExceptionMessage(TJS_W("JPEG XR is not supported on Switch"));
}
void TVPLoadHeaderJXR(void *, tTJSBinaryStream *, iTJSDispatch2 **) {
    TVPThrowExceptionMessage(TJS_W("JPEG XR is not supported on Switch"));
}
void TVPSaveAsJXR(void *, tTJSBinaryStream *, const iTVPBaseBitmap *,
                  const ttstr &, iTJSDispatch2 *) {
    TVPThrowExceptionMessage(TJS_W("JPEG XR is not supported on Switch"));
}
bool TVPAcceptSaveAsJXR(void *, const ttstr &, iTJSDispatch2 **) {
    return false;
}
