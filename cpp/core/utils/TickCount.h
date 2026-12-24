//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// safe 64bit System Tick Count
//---------------------------------------------------------------------------
#ifndef TickCountH
#define TickCountH

#include "tjsTypes.h"

//---------------------------------------------------------------------------
TJS_EXP_FUNC_DEF(tjs_uint64, TVPGetTickCount, ());

extern tjs_uint32 TVPGetRoughTickCount32();
// the clock of the game: every reader goes through here, so that all of it stands still together
// while the app is in the background

extern void TVPSuspendTickCount();
extern void TVPResumeTickCount();

extern tjs_uint32 TVPGetSystemTickCount32();
// the clock of the system, from the platform

extern void TVPStartTickCount();
// this must be called before TVPGetTickCount(), in main thread.
// this function can be called more than one time.
//---------------------------------------------------------------------------

#endif
