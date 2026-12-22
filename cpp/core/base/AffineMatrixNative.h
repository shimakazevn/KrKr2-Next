#pragma once
#include "tjsNative.h"

// The KAG scripts compute the position of every layer in every frame with a
// 4x4 matrix class written in TJS. Creating one copies about 50 members, and each
// multiplication is hundreds of name lookups. This replaces the class by the same
// formulas in C++.
//
// Call it after a script was executed; it does nothing unless that was
// AffineMatrix.tjs. The script class stays when it has members this one does not
// know or when both do not compute the same.
void TVPReplaceAffineMatrixClass(const ttstr &storage, iTJSDispatch2 *context);
