//
// EmoteMetadata.h — what the "metadata" of an E-mote model says about its
// variables, timelines and pendulums. Plain data without engine types.
//
#pragma once

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace motion::core {

    // From its time on, the variable travels to this value and arrives one frame
    // before the next keyframe. An empty keyframe leaves the variable alone.
    struct EmoteKeyframe {
        double time = 0.0;
        double value = 0.0;
        float power = 1.0f; // of the elapsed share, see emoteEasingPower()
        bool empty = true;
    };

    struct EmoteTimelineTrack {
        std::string varId;
        bool instant = false; // listed in instantVariableList
        std::vector<EmoteKeyframe> keyframes;
    };

    struct EmoteTimelineDef {
        std::string label;
        bool isDiff = false;
        double loopBegin = -1.0; // below 0: plays once
        double loopEnd = -1.0;
        double lastTime = -1.0;
        std::vector<EmoteTimelineTrack> tracks;
    };

    struct EmoteVariableFrameItem {
        std::string label;
        float frame = 0.0f;
    };

    // The pictures of an expression lie on strips ("edge") of one axis. A value
    // slides along its strip and only changes strips at places that look the same
    // ("node").
    struct EmoteFrameGraph {
        std::vector<std::pair<float, float>> edges;
        std::vector<std::vector<float>> nodes;
    };

    struct EmoteEyeControlDef {
        std::string label;
        int beginFrame = 0;
        int endFrame = 10;
        bool blink = false;
        float blinkFrameCount = 48.0f;
        float blinkIntervalMin = 120.0f;
        float blinkIntervalMax = 400.0f;
        EmoteFrameGraph graph;
    };

    struct EmoteEyebrowControlDef {
        std::string label;
        int beginFrame = 0;
        EmoteFrameGraph graph;
    };

    struct EmoteMouthControlDef {
        std::string label;     // the shape, changes at once
        std::string talkLabel; // how far it is open
        int beginFrame = 0;
    };

    // One variable (arm_type) that picks which of several parts is visible. The
    // parts cross-fade, the variable jumps.
    struct EmoteSelectorDef {
        struct Option {
            std::string label;
            float on = 0.0f;
            float off = 1.0f;
        };
        std::string label;
        std::vector<Option> options;
    };

    // Two variables that share one range. 0: a square squeezed into a disc,
    // 1: cut off at the disc.
    struct EmoteClampDef {
        int type = 0;
        std::string lr, ud;
        double min = -30.0;
        double max = 30.0;
    };

    struct EmoteVec2 {
        float x = 0.0f;
        float y = 0.0f;
    };

    // A weight on a spring below baseLayer.
    struct EmoteBustDef {
        std::string baseLayer, lr, ud;
        float gravity = 0.0f, spring = 0.0f, friction = 0.0f;
        float scaleX = 1.0f, scaleY = 1.0f;
        // at rest
        EmoteVec2 origin, pos, velocity;
        float offset = 0.0f;
    };

    // Two weights on strings, one below the other: hair and ornaments.
    struct EmotePendulumDef {
        std::string baseLayer, lr, lrm, ud;
        float gravity = 0.0f, frictionX = 0.0f, frictionY = 0.0f;
        float pull = 0.0f;  // b_rate: of the upper string
        float bound = 0.0f; // v_bound: of the lower string
        int udSegment = 0;  // ud_eft
        float bendSpeed = 0.0f, bendVolume = 0.0f;
        float length[2] = { 0.0f, 0.0f };
        float scaleX[2] = { 1.0f, 1.0f };
        float scaleY[2] = { 1.0f, 1.0f };
        // at rest
        EmoteVec2 origin, pos[2], velocity[2];
        float offset = 0.0f, bendPhase = 0.0f, bendStrength = 0.0f;
    };

    // A variable that steps through a list of values again and again.
    struct EmoteOrbitDef {
        std::string label;
        double interval = 0.0; // frames of one round
        bool tween = false;    // slide to the next value instead of jumping
        std::vector<double> values;
    };

    struct EmoteRange {
        double min = 1.7976931348623157e308, max = -1.7976931348623157e308;
    };

    struct EmoteModelMetadata {
        bool mirror = false;                    // the whole model is drawn mirrored
        std::vector<std::string> mirroredNames; // parts of the names of variables that change sign then
        float scale = 1.0f;
        std::vector<EmoteTimelineDef> timelines;
        std::vector<std::string> instants; // variables that difference timelines do not mix
        std::unordered_map<std::string, std::vector<EmoteVariableFrameItem>> variableFrames;
        std::unordered_map<std::string, EmoteRange> variableRanges;
        std::vector<std::string> variableKeys;
        std::vector<EmoteBustDef> busts;
        std::vector<EmotePendulumDef> hairs;
        std::vector<EmotePendulumDef> parts;
        std::vector<EmoteEyeControlDef> eyes;
        std::vector<EmoteEyebrowControlDef> eyebrows;
        std::vector<EmoteMouthControlDef> mouths;
        std::vector<std::string> transitions;
        std::vector<EmoteSelectorDef> selectors;
        std::vector<std::string> immediates; // immediateControl
        std::vector<EmoteClampDef> clamps;
        std::vector<EmoteOrbitDef> orbits;
    };

} // namespace motion::core
