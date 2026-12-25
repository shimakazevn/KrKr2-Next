// The layers that films of VideoOverlay in one of its overlay modes are shown on. In the original engine such a film is a window of its own above everything.
// Here it is a layer above all in the first primary layer, which a draw device with several of them (DrawDeviceD3D) may not show at all: such a device lays the
// films on the screen itself, last.
#pragma once
#include <algorithm>
#include <vector>

class tTJSNI_BaseLayer;

// A film that is on, above everything, and does not begin again by itself; and to end it as if it were over. VideoOvlImpl.cpp
bool TVPFilmIsOn();
void TVPEndFilms();

inline std::vector<tTJSNI_BaseLayer *> &TVPFilmLayers() { // of the engine thread
    static std::vector<tTJSNI_BaseLayer *> list;
    return list;
}
inline void TVPForgetFilmLayer(tTJSNI_BaseLayer *layer) {
    auto &list = TVPFilmLayers();
    if(!list.empty()) list.erase(std::remove(list.begin(), list.end(), layer), list.end());
}
