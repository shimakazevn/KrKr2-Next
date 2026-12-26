#include "WaveMixer.h"
#include "tjsCommHead.h"

#ifdef __APPLE__
#include <OpenAL/al.h>
#include <OpenAL/alc.h>
#else

#include <AL/alc.h>
#include <AL/alext.h>

#endif
#ifdef __ANDROID__

#include "oboe/Oboe.h"

#endif

#include "DebugIntf.h"
#include "SysInitIntf.h"
#include "TickCount.h"
#include "WaveImpl.h"
#include <SDL2/SDL.h>
extern "C" {
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}
#include "FFmpegCompat.h"
#include <algorithm>
#include <assert.h>
#include <iomanip>
#include <cmath>
#include <math.h>
#include <memory>
#include <sstream>
#include <string.h>
#include <thread>
#include <chrono>
#include <unordered_set>

class iTVPAudioRenderer;

static iTVPAudioRenderer *TVPAudioRenderer;

template <int ch>
void MixAudioS16CPP(void *dst, const void *src, int samples, int16_t *volume) {
    int16_t *dst16 = (int16_t *)dst;
    const int16_t *src16 = (const int16_t *)src;
    while(samples--) {
        for(int i = 0; i < ch; ++i) {
            // plain sum: anything else distorts sounds that play together
            int sample = ((*src16++ * volume[i]) >> 14) + *dst16;
            *dst16++ = std::clamp(sample, -32768, 32767);
        }
    }
}

template <int ch>
void MixAudioF32CPP(void *dst, const void *src, int samples, int16_t *volume) {
    float *dst32 = (float *)dst;
    const float *src32 = (const float *)src;
    const float fmaxvolume = 1.0f / 16384 /*tTVPSoundBuffer::MAX_VOLUME*/;
    float fvolume[ch];
    for(int i = 0; i < ch; ++i)
        fvolume[i] = volume[i] * fmaxvolume;
    while(samples--) {
        for(int i = 0; i < ch; ++i) {
            *dst32++ += *src32++ * fvolume[i];
        }
    }
}

// Rounds off the peaks of a mix that would clip; quieter samples pass unchanged.
static void LimitPeaksF32(float *buf, int count) {
    const float knee = 0.9f;
    for(int i = 0; i < count; ++i) {
        float a = std::fabs(buf[i]);
        if(a > knee) {
            a = knee + (1.0f - knee) * std::tanh((a - knee) / (1.0f - knee));
            buf[i] = std::copysign(a, buf[i]);
        }
    }
}

// Converts the sound of one stream to the format of the device. The state is
// kept between calls: converting each block on its own leaves a gap in the wave
// at every block border, which is heard as crackle.
class tTVPStreamConverter {
    SwrContext *_swr = nullptr;
    int _in_frame, _out_frame;
    bool _signed8;

    static bool FormatOf(int sdlformat, AVSampleFormat &fmt) {
        switch(sdlformat) {
            case AUDIO_S8:
                fmt = AV_SAMPLE_FMT_U8; // flipped in Convert
                return true;
            case AUDIO_S16LSB:
                fmt = AV_SAMPLE_FMT_S16;
                return true;
            case AUDIO_S32LSB:
                fmt = AV_SAMPLE_FMT_S32;
                return true;
            case AUDIO_F32LSB:
                fmt = AV_SAMPLE_FMT_FLT;
                return true;
            default:
                return false;
        }
    }

public:
    static tTVPStreamConverter *Create(const SDL_AudioSpec &in,
                                       const SDL_AudioSpec &out) {
        AVSampleFormat infmt, outfmt;
        if(!FormatOf(in.format, infmt) || !FormatOf(out.format, outfmt))
            return nullptr;
        SwrContext *swr = swr_alloc_set_opts(
            nullptr, av_get_default_channel_layout(out.channels), outfmt,
            out.freq, av_get_default_channel_layout(in.channels), infmt,
            in.freq, 0, nullptr);
        if(!swr)
            return nullptr;
        // mono at full level on both sides, the default is 3 dB lower
        static const double mono[] = { 1.0, 1.0 };
        if((in.channels == 1 && out.channels == 2 &&
            swr_set_matrix(swr, mono, 1) < 0) ||
           swr_init(swr) < 0) {
            swr_free(&swr);
            return nullptr;
        }
        auto *c = new tTVPStreamConverter;
        c->_swr = swr;
        c->_in_frame = SDL_AUDIO_BITSIZE(in.format) / 8 * in.channels;
        c->_out_frame = SDL_AUDIO_BITSIZE(out.format) / 8 * out.channels;
        c->_signed8 = in.format == AUDIO_S8;
        return c;
    }

    ~tTVPStreamConverter() { swr_free(&_swr); }

    void Reset() { swr_init(_swr); }

    std::vector<uint8_t> Convert(const uint8_t *in, unsigned int len) {
        std::vector<uint8_t> flipped;
        if(_signed8) {
            flipped.assign(in, in + len);
            for(uint8_t &v : flipped)
                v ^= 0x80;
            in = flipped.data();
        }
        const int frames = len / _in_frame;
        std::vector<uint8_t> out;
        const int room = swr_get_out_samples(_swr, frames);
        if(room <= 0)
            return out;
        out.resize(static_cast<size_t>(room) * _out_frame);
        uint8_t *dst = out.data();
        const int n = swr_convert(_swr, &dst, room, &in, frames);
        out.resize(static_cast<size_t>(std::max(n, 0)) * _out_frame);
        return out;
    }
};

typedef void(FAudioMix)(void *dst, const void *src, int samples,
                        int16_t *volume);

static FAudioMix *_AudioMixS16[8] = { // 7.1 max
    &MixAudioS16CPP<1>, &MixAudioS16CPP<2>, &MixAudioS16CPP<3>,
    &MixAudioS16CPP<4>, &MixAudioS16CPP<5>, &MixAudioS16CPP<6>,
    &MixAudioS16CPP<7>, &MixAudioS16CPP<8>
};
static FAudioMix *_AudioMixF32[8] = { // 7.1 max
    &MixAudioF32CPP<1>, &MixAudioF32CPP<2>, &MixAudioF32CPP<3>,
    &MixAudioF32CPP<4>, &MixAudioF32CPP<5>, &MixAudioF32CPP<6>,
    &MixAudioF32CPP<7>, &MixAudioF32CPP<8>
};

extern "C" void TVPWaveMixer_ASM_Init(FAudioMix **func16, FAudioMix **func32);

class tTVPSoundBuffer : public iTVPSoundBuffer {
public:
    bool _playing = false;
    float _volume = 1;
    float _pan = 0;
    const signed int MAX_VOLUME = 16384; // limit in signed 16bit
    int16_t _volume_raw[8];
    std::unique_ptr<tTVPStreamConverter> _cvt;
    std::mutex _cvt_mtx; // taken before _buffer_mtx
    int _frame_size = 0;
    int _out_frame_size = 0;

    void RecalcVolume() {
        if(_pan > 0) {
            _volume_raw[0] = (1.0f - _pan) * _volume * MAX_VOLUME;
        } else {
            _volume_raw[0] = _volume * MAX_VOLUME;
        }
        if(_pan < 0) {
            _volume_raw[1] = (_pan + 1.0f) * _volume * MAX_VOLUME;
        } else {
            _volume_raw[1] = _volume * MAX_VOLUME;
        }
        _volume_raw[2] = _volume_raw[0]; // for SIMD
        _volume_raw[3] = _volume_raw[1];
    }

    std::mutex _buffer_mtx;
    std::deque<std::vector<uint8_t>> _buffers;
    tjs_uint _sendedFrontBuffer = 0;
    tjs_uint _sendedSamples = 0, _inCachedSamples = 0;

    tTVPSoundBuffer(int framesize, tTVPStreamConverter *cvt,
                    int out_framesize = 0) :
        _frame_size(framesize), _cvt(cvt),
        _out_frame_size(out_framesize > 0 ? out_framesize : framesize) {
        RecalcVolume();
    }

    ~tTVPSoundBuffer() override;

    void Release() override { delete this; }

    void Play() override { _playing = true; }

    void Pause() override { _playing = false; }

    void Stop() override {
        _playing = false;
        Reset();
    }

    void Reset() override {
        std::lock_guard<std::mutex> cvtlk(_cvt_mtx);
        if(_cvt)
            _cvt->Reset();
        std::lock_guard<std::mutex> lk(_buffer_mtx);
        _buffers.clear();
        _inCachedSamples = 0;
        _sendedFrontBuffer = 0;
        _sendedSamples = 0;
    }

    bool IsPlaying() override { return _playing; }

    void SetVolume(float v) override {
        _volume = v;
        RecalcVolume();
    }

    float GetVolume() override { return _volume; }

    void SetPan(float v) override {
        _pan = v;
        RecalcVolume();
    }

    float GetPan() override { return _pan; }

    void AppendBuffer(const void *_inbuf,
                      unsigned int inlen /*, int tag = 0*/) override {
        if(_cvt) {
            std::lock_guard<std::mutex> cvtlk(_cvt_mtx);
            std::vector<uint8_t> buffer =
                _cvt->Convert(static_cast<const uint8_t *>(_inbuf), inlen);
            std::lock_guard<std::mutex> lk(_buffer_mtx);
            _inCachedSamples += buffer.size() / _out_frame_size;
            _buffers.emplace_back();
            _buffers.back().swap(buffer);
        } else {
            std::lock_guard<std::mutex> lk(_buffer_mtx);
            _buffers.emplace_back((uint8_t *)_inbuf,
                                  ((uint8_t *)_inbuf) + inlen);
            _inCachedSamples += inlen / _frame_size;
        }
    }

    bool IsBufferValid() override {
        return true; // unlimited buffer size
                     // return !_buffers.empty(); // thread safe if
                     // read only
    }

    tjs_uint GetLatencySamples() override;

    // 	virtual void SetSampleOffset(tjs_uint n) override {
    // 		_sendedSamples = n;
    // 	}
    int GetRemainBuffers() override { return _buffers.size(); }

    tjs_uint GetCurrentPlaySamples() override;

    float GetLatencySeconds() override;

    void FillBuffer(uint8_t *out, int len);
};

class iTVPAudioRenderer {
protected:
    SDL_AudioSpec _spec;
    std::mutex _streams_mtx;
    std::unordered_set<tTVPSoundBuffer *> _streams;
    int _frame_size = 0;

public:
    iTVPAudioRenderer() {
        memset(&_spec, 0, sizeof(_spec));
        _spec.freq = 48000;
        _spec.format = AUDIO_S16;
        _spec.channels = 2;
        _spec.callback = [](void *p, Uint8 *s, int l) {
            memset(s, 0, l);
            ((iTVPAudioRenderer *)p)->FillBuffer(s, l);
        };
        _spec.userdata = this;
        _spec.size = 4;
        _frame_size = 4;
    }

    void InitMixer() {
#ifdef __APPLE__
        // else SDL has iOS mix the game with other apps and lower their volume
        SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");
#endif
        if(SDL_Init(SDL_INIT_AUDIO) < 0) { // for format converter
            SDL_Log("Fail to initialize audio.");
            return;
        }
    }

    FAudioMix *DoMixAudio;

    void SetupMixer() {
        if(_spec.format == AUDIO_S16LSB) {
            DoMixAudio = _AudioMixS16[_spec.channels - 1];
        } else if(_spec.format == AUDIO_F32LSB) {
            DoMixAudio = _AudioMixF32[_spec.channels - 1];
        } else {
            DoMixAudio = [](void *dst, const void *src, int samples,
                            int16_t *volume) {};
        }
    }

    virtual bool Init() = 0;

    virtual tTVPSoundBuffer *CreateStream(tTVPWaveFormat &fmt, int bufcount) {
        SDL_AudioSpec spec;
        memset(&spec, 0, sizeof(spec));
        spec.freq = fmt.SamplesPerSec;
        spec.channels = fmt.Channels;
        if(fmt.IsFloat) {
            spec.format = AUDIO_F32LSB;
        } else {
            switch(fmt.BitsPerSample) {
                case 8:
                    spec.format = AUDIO_S8;
                    break;
                case 16:
                    spec.format = AUDIO_S16LSB;
                    break;
                case 32:
                    spec.format = AUDIO_S32LSB;
                    break;
                default:
                    return nullptr;
            }
        }
        tTVPStreamConverter *cvt = nullptr;
        if(spec.freq != _spec.freq || spec.channels != _spec.channels ||
           spec.format != _spec.format) {
            cvt = tTVPStreamConverter::Create(spec, _spec);
            if(!cvt) {
                SDL_Log("CreateStream: no conversion from %dHz,%dch,fmt=%x to "
                        "%dHz,%dch,fmt=%x",
                        spec.freq, spec.channels, spec.format, _spec.freq,
                        _spec.channels, _spec.format);
                return nullptr;
            }
        }

        tTVPSoundBuffer *s =
            new tTVPSoundBuffer(fmt.BytesPerSample * fmt.Channels, cvt,
                                cvt ? _frame_size : 0);
        std::lock_guard<std::mutex> lk(_streams_mtx);
        _streams.emplace(s);
        return s;
    }

    void ReleaseStream(tTVPSoundBuffer *s) {
        std::lock_guard<std::mutex> lk(_streams_mtx);
        _streams.erase(s);
    }

    void FillBuffer(Uint8 *buf, int len) {
        // memset(buf, 0, len);
        std::lock_guard<std::mutex> lk(_streams_mtx);
        for(tTVPSoundBuffer *s : _streams) {
            s->FillBuffer(buf, len);
        }
        if(_spec.format == AUDIO_F32LSB)
            LimitPeaksF32(reinterpret_cast<float *>(buf), len / 4);
    }

    int MixAudio(uint8_t *dst, uint8_t *src, int len, int16_t *vol) {
        int samples = len / _frame_size;
        DoMixAudio(dst, src, samples, vol);
        return samples;
    }

    const SDL_AudioSpec &GetSpec() { return _spec; }

    virtual int32_t GetUnprocessedSamples() { return 0; }
};

tTVPSoundBuffer::~tTVPSoundBuffer() {
    Stop();
    TVPAudioRenderer->ReleaseStream(this);
}

tjs_uint tTVPSoundBuffer::GetLatencySamples() {
    int32_t samples = TVPAudioRenderer->GetUnprocessedSamples();
    return samples + _inCachedSamples;
}

tjs_uint tTVPSoundBuffer::GetCurrentPlaySamples() {
    int32_t samples = TVPAudioRenderer->GetUnprocessedSamples();
    if(samples > _sendedSamples)
        return 0;
    return _sendedSamples - samples; // -GetLatencySamples();
}

float tTVPSoundBuffer::GetLatencySeconds() {
    return GetLatencySamples() / TVPAudioRenderer->GetSpec().freq;
}

void tTVPSoundBuffer::FillBuffer(uint8_t *out, int len) {
    if(!_playing)
        return;
    std::lock_guard<std::mutex> lk(_buffer_mtx);
    while(len > 0 && !_buffers.empty()) {
        std::vector<uint8_t> &buf = _buffers.front();
        if(buf.size() > _sendedFrontBuffer) {
            int n = std::min((size_t)len, buf.size() - _sendedFrontBuffer);
            int samples = TVPAudioRenderer->MixAudio(
                out, &buf.front() + _sendedFrontBuffer, n, _volume_raw);
            _sendedSamples += samples;
            _inCachedSamples -= samples;
            _sendedFrontBuffer += n;
            out += n;
            len -= n;
        }
        if(_sendedFrontBuffer >= buf.size()) {
            _sendedFrontBuffer = 0;
            _buffers.pop_front();
        }
    }
}

class tTVPAudioRendererSDL : public iTVPAudioRenderer {
    SDL_AudioDeviceID _playback_id;

public:
    bool Init() override {
        InitMixer();
        _playback_id = SDL_OpenAudioDevice(nullptr, false, &_spec, &_spec,
                                           SDL_AUDIO_ALLOW_ANY_CHANGE);
        if(_playback_id <= 0) {
            SDL_Log("Fail to open audio @%dHz.", _spec.freq);
            return false;
        }
        _frame_size = SDL_AUDIO_BITSIZE(_spec.format) / 8 * _spec.channels;
        SDL_Log("Audio Device: %s", SDL_GetCurrentAudioDriver());
        SDL_PauseAudioDevice(_playback_id, false);
        SetupMixer();
        return true;
    }
};

#ifdef __ANDROID__

class tTVPAudioRendererOboe : public iTVPAudioRenderer,
                              public oboe::AudioStreamCallback {
    std::shared_ptr<oboe::AudioStream> _oboeAudioStream;
    std::mutex _oboe_mtx;

    std::shared_ptr<oboe::AudioStream> GetStream() {
        std::lock_guard<std::mutex> lk(_oboe_mtx);
        return _oboeAudioStream;
    }

    oboe::Result Open(bool same_format) {
        oboe::AudioStreamBuilder builder;
        builder.setChannelCount(2);
        builder.setCallback(this);
        if(same_format) {
            // the sounds are already converted for the first device
            builder.setSampleRate(_spec.freq);
            builder.setFormat(_spec.format == AUDIO_F32LSB
                                  ? oboe::AudioFormat::Float
                                  : oboe::AudioFormat::I16);
            builder.setFormatConversionAllowed(true);
            builder.setSampleRateConversionQuality(
                oboe::SampleRateConversionQuality::High);
        }
        std::shared_ptr<oboe::AudioStream> stream;
        oboe::Result result = builder.openStream(stream);
        if(result == oboe::Result::OK) {
            std::lock_guard<std::mutex> lk(_oboe_mtx);
            _oboeAudioStream = stream;
        }
        return result;
    }

public:
    virtual ~tTVPAudioRendererOboe() {
        if(auto stream = GetStream())
            stream->close();
    }

    bool Init() override {
        InitMixer();
        if(Open(false) == oboe::Result::OK) {
            auto stream = GetStream();
            _spec.freq = stream->getSampleRate();
            switch(stream->getFormat()) {
                case oboe::AudioFormat::Float:
                    _spec.format = AUDIO_F32LSB;
                    break;
                default:
                    _spec.format = AUDIO_S16LSB;
                    break;
            }
            _frame_size = SDL_AUDIO_BITSIZE(_spec.format) / 8 * _spec.channels;
            SetupMixer();
            stream->requestStart();
            SDL_Log("Audio Device: Oboe @%dHz", _spec.freq);
            return true;
        }
        SDL_Log("Fail to open Oboe audio");
        return false;
    }

    // Android closes the stream when the output changes (headphones, Bluetooth);
    // without a new one the game stays silent. Called on a thread of its own.
    void onErrorAfterClose(oboe::AudioStream *, oboe::Result error) override {
        for(int i = 0; i < 20; ++i) {
            if(Open(true) == oboe::Result::OK) {
                GetStream()->requestStart();
                SDL_Log("Audio Device: reopened after %s",
                        oboe::convertToText(error));
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        SDL_Log("Audio Device: could not be reopened");
    }

    virtual oboe::DataCallbackResult onAudioReady(oboe::AudioStream *oboeStream,
                                                  void *audioData,
                                                  int32_t numFrames) override {
        int len = _frame_size * numFrames;
        memset(audioData, 0, _frame_size * numFrames);
        // if (oboeStream == _oboeAudioStream)
        FillBuffer((uint8_t *)audioData, len);
        // 		else
        // 			fillCaptureBuffer((uint8_t*)audioData, /*Mono*/2
        // * numFrames);
        return oboe::DataCallbackResult::Continue;
    }

    virtual int32_t GetUnprocessedSamples() {
        int64_t hardwareFrameIndex;
        int64_t timeNanoseconds;
        auto stream = GetStream();
        if(!stream)
            return 0;
        oboe::Result result = stream->getTimestamp(
            CLOCK_MONOTONIC, &hardwareFrameIndex, &timeNanoseconds);
        if(result != oboe::Result::OK) { // OpenSL TODO accumulate calc
            return 0;
        }
        int64_t appFrameIndex = stream->getFramesWritten();
        return appFrameIndex - hardwareFrameIndex;
    }
};

#endif

class tTVPSoundBufferAL : public tTVPSoundBuffer {
    typedef tTVPSoundBuffer inherit;

    ALuint _alSource;
    ALenum _alFormat;
    ALuint *_bufferIds, *_bufferIds2;
    tjs_uint *_bufferSize;
    tjs_uint _bufferCount;
    int _bufferIdx = -1;
    tTVPWaveFormat _format;

public:
    tTVPSoundBufferAL(tTVPWaveFormat &desired, int bufcount) :
        tTVPSoundBuffer(desired.BytesPerSample * desired.Channels, nullptr),
        _bufferCount(bufcount) {
        _bufferIds = new ALuint[bufcount];
        _bufferIds2 = new ALuint[bufcount];
        _bufferSize = new tjs_uint[bufcount];
        _format = desired;
        alGenSources(1, &_alSource);
        alGenBuffers(_bufferCount, _bufferIds);
        alSourcef(_alSource, AL_GAIN, 1.0f);
        if(desired.Channels == 1) {
            switch(desired.BitsPerSample) {
                case 8:
                    _alFormat = AL_FORMAT_MONO8;
                    break;
                case 16:
                    _alFormat = AL_FORMAT_MONO16;
                    break;
                default:
                    assert(false);
            }
        } else if(desired.Channels == 2) {
            switch(desired.BitsPerSample) {
                case 8:
                    _alFormat = AL_FORMAT_STEREO8;
                    break;
                case 16:
                    _alFormat = AL_FORMAT_STEREO16;
                    break;
                default:
                    assert(false);
            }
        } else {
            assert(false);
        }
    }

    ~tTVPSoundBufferAL() override {
        alDeleteBuffers(_bufferCount, _bufferIds);
        alDeleteSources(1, &_alSource);
        delete[] _bufferIds;
        delete[] _bufferIds2;
        delete[] _bufferSize;
    }

    bool IsBufferValid() override {
        ALint processed = 0;
        alGetSourcei(_alSource, AL_BUFFERS_PROCESSED, &processed);
        if(processed > 0)
            return true;
        ALint queued = 0;
        alGetSourcei(_alSource, AL_BUFFERS_QUEUED, &queued);
        return queued < _bufferCount;
    }

    void AppendBuffer(const void *buf,
                      unsigned int len /*, int tag = 0*/) override {
        if(len <= 0)
            return;
        std::lock_guard<std::mutex> lk(_buffer_mtx);

        /* First remove any processed buffers. */
        ALint processed = 0;
        alGetSourcei(_alSource, AL_BUFFERS_PROCESSED, &processed);
        if(processed > 0) {
            alSourceUnqueueBuffers(_alSource, processed, _bufferIds2);
            checkerr("alSourceUnqueueBuffers");
            for(int i = 0; i < processed; ++i) {
                for(int j = 0; j < _bufferCount; ++j) {
                    if(_bufferIds[j] == _bufferIds2[i]) {
                        _sendedSamples += _bufferSize[j] / _frame_size;
                        break;
                    }
                }
            }
        }

        /* Refill the buffer queue. */
        ALint queued = 0;
        alGetSourcei(_alSource, AL_BUFFERS_QUEUED, &queued);

        if(queued >= _bufferCount)
            return;
        ++_bufferIdx;
        if(_bufferIdx >= _bufferCount)
            _bufferIdx = 0;
        ALuint bufid = _bufferIds[_bufferIdx];
        alBufferData(bufid, _alFormat, buf, len, _format.SamplesPerSec);
        checkerr("alBufferData");
        alSourceQueueBuffers(_alSource, 1, &bufid);
        checkerr("alSourceQueueBuffers");
        //_tags[_bufferIdx] = tag;
        _bufferSize[_bufferIdx] = len;
    }

    void Reset() override {
        inherit::Reset();
        std::lock_guard<std::mutex> lk(_buffer_mtx);
        alSourceRewind(_alSource);
        alSourcei(_alSource, AL_BUFFER, 0);
    }

    void Pause() override {
        alSourcePause(_alSource);
        checkerr("Pause");
        _playing = false;
    }

    static void checkerr(const char *funcname);

    void Play() override {
        ALenum state;
        alGetSourcei(_alSource, AL_SOURCE_STATE, &state);
        checkerr("Play");
        if(state != AL_PLAYING) {
            alSourcePlay(_alSource);
            checkerr("Play");
        }

        _playing = true;
    }

    void Stop() override {
        alSourceStop(_alSource);
        checkerr("Stop");
        Reset();
        _bufferIdx = -1;
        _playing = false;
    }

    void SetVolume(float volume) override {
        alSourcef(_alSource, AL_GAIN, volume);
        checkerr("SetVolume");
    }

    float GetVolume() override {
        float volume = 0;
        alGetSourcef(_alSource, AL_GAIN, &volume);
        return volume;
    }

    void SetPan(float pan) override {
        float sourcePosAL[] = { pan, 0.0f, 0.0f };
        alSourcefv(_alSource, AL_POSITION, sourcePosAL);
    }

    float GetPan() override {
        float sourcePosAL[3];
        alGetSourcefv(_alSource, AL_POSITION, sourcePosAL);
        return sourcePosAL[0];
    }

    bool IsPlaying() override {
        ALenum state;
        alGetSourcei(_alSource, AL_SOURCE_STATE, &state);
        return state == AL_PLAYING;
    }

    void SetPosition(float x, float y, float z) override {
        float sourcePosAL[] = { x, y, z };
        alSourcefv(_alSource, AL_POSITION, sourcePosAL);
        checkerr("SetPosition");
    }

    int GetRemainBuffers() override {
        ALint processed, queued = 0;
        alGetSourcei(_alSource, AL_BUFFERS_PROCESSED, &processed);
        alGetSourcei(_alSource, AL_BUFFERS_QUEUED, &queued);
        return queued - processed;
    }

    tjs_uint GetLatencySamples() override {
        std::lock_guard<std::mutex> lk(_buffer_mtx);
        ALint offset = 0, queued = 0;
        alGetSourcei(_alSource, AL_BYTE_OFFSET, &offset);
        alGetSourcei(_alSource, AL_BUFFERS_QUEUED, &queued);
        int remainBuffers = queued;
        if(remainBuffers == 0)
            return 0;
        tjs_int total = -offset;
        for(int i = 0; i < remainBuffers; ++i) {
            int idx = _bufferIdx + 1 - remainBuffers + i;
            if(idx >= _bufferCount)
                idx -= _bufferCount;
            else if(idx < 0)
                idx += _bufferCount;
            total += _bufferSize[idx];
        }
        return total / _frame_size;
    }

    float GetLatencySeconds() override {
        return (float)GetLatencySamples() / _format.SamplesPerSec;
    }

    tjs_uint GetCurrentPlaySamples() override {
        ALint offset = 0;
        alGetSourcei(_alSource, AL_SAMPLE_OFFSET, &offset);
        return _sendedSamples + offset;
    }
};

class tTVPAudioRendererAL : public iTVPAudioRenderer {
    ALCdevice *_device = nullptr;
    ALCcontext *_context = nullptr;

public:
    virtual ~tTVPAudioRendererAL() {
        if(_context) {
            // alDeleteSources(TVP_MAX_AUDIO_COUNT, _alSources);
            alcMakeContextCurrent(nullptr);
            alcDestroyContext(_context);
        }
        if(_device)
            alcCloseDevice(_device);
    }

    bool Init() override {
        ALboolean enumeration =
            alcIsExtensionPresent(nullptr, "ALC_ENUMERATION_EXT");
        if(enumeration == AL_FALSE) {
            // enumeration not supported
            _device = alcOpenDevice(nullptr);
        } else {
            // enumeration supported
            const ALCchar *devices =
                alcGetString(nullptr, ALC_DEVICE_SPECIFIER);
            std::vector<std::string> alldev;
            ttstr log(TJS_W("(info) Sound Driver/Device found : "));
            while(*devices) {
                TVPAddImportantLog(log + devices);
                alldev.emplace_back(devices);
                devices += alldev.back().length();
            }
            _device = alcOpenDevice(alldev.empty() ? nullptr
                                                   : alldev[0].c_str());
        }
        if(!_device)
            return false;

        _context = alcCreateContext(_device, nullptr);
        alcMakeContextCurrent(_context);

        return true;
    }

    tTVPSoundBuffer *CreateStream(tTVPWaveFormat &fmt, int bufcount) override {
        tTVPSoundBuffer *s = new tTVPSoundBufferAL(fmt, bufcount);
        _streams.emplace(s);
        return s;
    }

    ALCcontext *GetContext() { return _context; }
};

void tTVPSoundBufferAL::checkerr(const char *funcname) {
#if _DEBUG
    ALCcontext *ctx =
        static_cast<tTVPAudioRendererAL *>(TVPAudioRenderer)->GetContext();
    if(alcGetCurrentContext() != ctx) {
        alcMakeContextCurrent(ctx);
    }
    ALenum err = alGetError();
    if(AL_NO_ERROR == err)
        return;
    SDL_Log("%s OpenAL Error %X", funcname, err);
#endif
}

static iTVPAudioRenderer *CreateAudioRenderer() {
    iTVPAudioRenderer *renderer = nullptr;
#ifdef __ANDROID__
    renderer = new tTVPAudioRendererOboe;
    if(renderer->Init())
        return renderer;
    delete renderer;
#elif defined(_MSC_VER) && 0
    renderer = new tTVPAudioRendererSDL;
    renderer->Init();
    return renderer;
#endif
    renderer = new tTVPAudioRendererAL;
    renderer->Init();
    return renderer;
}

void TVPInitDirectSound(int freq) {
    if(!TVPAudioRenderer) {
        TVPAudioRenderer = CreateAudioRenderer();
    }
    // TVPInitSoundOptions();
}

void TVPUninitDirectSound() {
    // nothing to do
}

iTVPSoundBuffer *TVPCreateSoundBuffer(tTVPWaveFormat &fmt, int bufcount) {
    return TVPAudioRenderer->CreateStream(fmt, bufcount);
}

#if 0
int TVPALSoundWrap::GetNextBufferIndex() {
    int n = _bufferIdx + 1;
    if (n >= TVPAL_BUFFER_COUNT) n = 0;
    return n;
}

void TVPALSoundWrap::SetSampleOffset(tjs_uint n /*= 0*/) {
    _samplesProcessed = n;
}
#endif
