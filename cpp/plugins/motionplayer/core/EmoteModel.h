//
// An E-mote character: the controls of EmotePlayer move the layers of a Motion.Player, and
// what swings hangs on points of these layers.
//
#pragma once

#include <memory>
#include <string>

#include "EmotePlayerCore.h"
#include "MotionPlayer.h"

namespace motion::core {

    class EmoteModel : public EmoteHost {
    public:
        MotionLibrary library;
        EmotePlayerCore controls{ *this };

        // chara and motion: "base" of the metadata
        void open(const std::string &chara, const std::string &motion) {
            _player = std::make_unique<MotionPlayer>(library);
            _player->setChara(chara);
            _player->play(motion, MotionPlayer::Force);
        }
        MotionPlayer *player() { return _player.get(); }
        const MotionPlayer *player() const { return _player.get(); }
        uint32_t color() const { return _color; }

        void setVariable(const std::string &name, double value) override {
            if(_player) _player->setVariable(name, value);
        }
        // 0x1006d330
        void setRootCoord(double x, double y) override {
            if(!_player) return;
            _player->root().own.x = x;
            _player->root().own.y = y;
        }
        void setRootScale(double scale) override {
            if(_player) _player->root().own.zoomX = _player->root().own.zoomY = scale;
        }
        void setRootAngle(double degrees) override {
            if(_player) _player->root().own.angle = degrees;
        }
        void setRootFlipX(bool flip) override {
            if(_player) _player->root().own.flipX = flip;
        }
        void setRootColor(uint32_t color) override { _color = color; }
        void setCamera(double a, double b, double c, double d, double x, double y) override {
            const double m[6] = { a, b, c, d, x, y };
            std::copy(std::begin(m), std::end(m), std::begin(camera));
        }
        void advance(double frames) override {
            if(_player) _player->frameProgress(frames);
        }
        // 0x1006d030
        bool pointOf(const std::string &layer, double &x, double &y) override {
            const MotionPlayer::Node *n = _player ? _player->findDeep(layer) : nullptr;
            if(!n || n->type != MotionPlayer::Shape || n->shape != 0 || n->current().empty) return false;
            x = n->point[0];
            y = n->point[1];
            return true;
        }
        bool hasVariable(const std::string &name) const override { return _player && _player->drives(name); }
        double variable(const std::string &name) const override { return _player ? _player->variable(name) : 0.0; }
        bool variableRange(const std::string &name, EmoteRange &range) const override { // 0x1002ef10
            double lo = range.min, hi = range.max;
            if(_player) _player->variableRange(name, lo, hi);
            if(!(lo <= hi)) return false;
            range.min = lo, range.max = hi;
            return true;
        }

        double camera[6] = { 1.0, 0.0, 0.0, 1.0, 0.0, 0.0 };

    private:
        std::unique_ptr<MotionPlayer> _player;
        uint32_t _color = 0xFF808080u;
    };

} // namespace motion::core
