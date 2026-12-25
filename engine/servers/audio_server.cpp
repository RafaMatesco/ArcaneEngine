#include "audio_server.h"
#include "raylib.h"
#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_set>
#include <vector>

namespace engine {

void AudioServer::Init(AssetManager& assets) {
    if (ready_) return;
    assets_ = &assets;
    InitAudioDevice();
    if (!IsAudioDeviceReady()) {
        return;
    }
    ::SetMasterVolume(masterVolume_);
    ready_ = true;
}

void AudioServer::ReleaseResources() {
    StopSceneAudio();
    if (!assets_) return;
    if (activeBgm_.IsValid()) {
        assets_->Release(activeBgm_);
        activeBgm_ = {};
    }
    for (SoundHandle h : ownedSfx_) {
        assets_->Release(h);
    }
    ownedSfx_.clear();
}

void AudioServer::CloseDevice() {
    ReleaseResources();
    if (ready_) {
        if (IsAudioDeviceReady()) {
            CloseAudioDevice();
        }
        ready_ = false;
    }
    assets_ = nullptr;
}

SoundHandle AudioServer::GenerateTone(const ProceduralToneDesc& desc) {
    if (!assets_ || !desc.key) return {};
    constexpr unsigned kSampleRate = 22050;
    const int frameCount = std::max(1, static_cast<int>(kSampleRate * desc.durationSec));
    std::vector<short> samples(frameCount);

    float phase = 0.0f;
    for (int i = 0; i < frameCount; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(frameCount);
        const float freq = desc.startFreq + (desc.endFreq - desc.startFreq) * t;
        const float attack = (t < 0.08f) ? (t / 0.08f) : 1.0f;
        const float env = attack * (1.0f - t) * (1.0f - t);
        phase += (2.0f * 3.14159265f * freq) / static_cast<float>(kSampleRate);
        const float tone = std::sin(phase) + 0.25f * std::sin(phase * 2.0f);
        const float noise = ((static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX)) * 2.0f - 1.0f);
        const float s = std::clamp(((1.0f - desc.noiseMix) * tone + desc.noiseMix * noise) * env * desc.amplitude, -1.0f, 1.0f);
        samples[i] = static_cast<short>(s * 32767.0f);
    }
    return assets_->CreateSound(desc.key, samples.data(), static_cast<unsigned>(frameCount), kSampleRate, 1);
}

SfxClip AudioServer::LoadSfxOrProcedural(const char* relPath, float fileVolume, const ProceduralToneDesc& fallback) {
    SfxClip clip{};
    if (!ready_ || !assets_) return clip;

    clip.handle = assets_->LoadSound(relPath, true);
    clip.volume = fileVolume;
    if (!clip.handle.IsValid()) {
        clip.handle = GenerateTone(fallback);
        clip.volume = 1.0f;
    }
    if (clip.handle.IsValid()) {
        ownedSfx_.push_back(clip.handle);
    }
    return clip;
}

SfxClip AudioServer::CreateProceduralSfx(const ProceduralToneDesc& desc) {
    SfxClip clip{};
    if (!ready_ || !assets_) return clip;
    clip.handle = GenerateTone(desc);
    clip.volume = 1.0f;
    if (clip.handle.IsValid()) {
        ownedSfx_.push_back(clip.handle);
    }
    return clip;
}

void AudioServer::Play(const SfxClip& clip, float pitch) {
    if (!ready_ || !assets_ || !clip.handle.IsValid()) return;
    if (Sound* s = assets_->GetSound(clip.handle)) {
        SetSoundVolume(*s, clip.volume);
        SetSoundPitch(*s, pitch);
        PlaySound(*s);
    }
}

void AudioServer::PlayThrottled(const SfxClip& clip, double minIntervalSec, double& inOutLastTime, float pitch) {
    if (!ready_) return;
    const double now = GetTime();
    if (now - inOutLastTime >= minIntervalSec) {
        inOutLastTime = now;
        Play(clip, pitch);
    }
}

void AudioServer::StartMusic(const char* relPath, float volume) {
    if (!ready_ || !assets_) return;
    if (activeBgm_.IsValid()) {
        assets_->Release(activeBgm_);
        activeBgm_ = {};
    }
    activeBgm_ = assets_->LoadMusic(relPath, true);
    if (Music* m = assets_->GetMusic(activeBgm_)) {
        SetMusicVolume(*m, volume);
        PlayMusicStream(*m);
    }
}

void AudioServer::UpdateStreams() {
    if (!ready_ || !assets_ || !activeBgm_.IsValid()) return;
    if (Music* m = assets_->GetMusic(activeBgm_)) {
        UpdateMusicStream(*m);
    }
}

void AudioServer::SetMasterVolume(float volume) {
    masterVolume_ = std::clamp(volume, 0.0f, 1.0f);
    if (ready_) {
        ::SetMasterVolume(masterVolume_);
    }
}

float AudioServer::ComputeSpatialGain(Vector3 listenerPos, Vector3 sourcePos,
                                      float minDist, float maxDist,
                                      float baseVolume, float listenerGain) {
    const float dist = Vector3Distance(listenerPos, sourcePos);
    const float mn = std::max(0.01f, minDist);
    const float mx = std::max(mn + 0.01f, maxDist);
    float atten = 1.0f;
    if (dist > mn) {
        const float t = std::clamp((dist - mn) / (mx - mn), 0.0f, 1.0f);
        atten = (1.0f - t) * (1.0f - t);
    }
    return std::clamp(baseVolume * listenerGain * atten, 0.0f, 2.0f);
}

void AudioServer::StopSceneAudio() {
    for (auto& [_, entry] : sceneSources_) {
        if (entry.loaded) {
            StopMusicStream(entry.stream);
            UnloadMusicStream(entry.stream);
            entry.loaded = false;
        }
    }
    sceneSources_.clear();
}

void AudioServer::SyncSceneAudio(
    const Scene& scene,
    const std::function<Vector3(Entity)>& posResolver,
    const std::function<std::string(AssetGuid)>& pathResolver,
    Vector3 fallbackListenerPos) {
    if (!ready_ || !pathResolver) return;

    // 1. Resolve posição/ganho do AudioListener ativo (ou câmera fallback)
    Vector3 listenerPos = fallbackListenerPos;
    float listenerGain = 1.0f;
    bool foundListener = false;
    scene.ForEach<AudioListener>([&](Entity e, const AudioListener& al) {
        if (!foundListener && al.active) {
            listenerPos = posResolver ? posResolver(e) : WorldPosition(scene, e);
            listenerGain = std::max(0.0f, al.gain);
            foundListener = true;
        }
    });

    auto entityKey = [](Entity e) -> uint64_t {
        return (static_cast<uint64_t>(e.generation) << 32) |
               static_cast<uint64_t>(e.index);
    };

    std::unordered_set<uint64_t> seen;
    scene.ForEach<AudioSource>([&](Entity e, const AudioSource& src) {
        const uint64_t key = entityKey(e);
        seen.insert(key);
        if (!src.clip.IsValid()) return;

        auto& entry = sceneSources_[key];
        if (!entry.loaded || !(entry.clip == src.clip)) {
            if (entry.loaded) {
                StopMusicStream(entry.stream);
                UnloadMusicStream(entry.stream);
                entry.loaded = false;
            }
            const std::string absPath = pathResolver(src.clip);
            if (!absPath.empty()) {
                Music m = LoadMusicStream(absPath.c_str());
                if (m.ctxData != nullptr) {
                    entry.stream = m;
                    entry.clip = src.clip;
                    entry.loaded = true;
                    entry.started = false;
                }
            }
        }
        if (!entry.loaded) return;

        entry.stream.looping = src.loop;
        const Vector3 srcPos = posResolver ? posResolver(e) : WorldPosition(scene, e);
        const float effVol = src.spatial
                                 ? ComputeSpatialGain(listenerPos, srcPos,
                                                      src.minDistance,
                                                      src.maxDistance,
                                                      src.volume, listenerGain)
                                 : std::clamp(src.volume * listenerGain, 0.0f, 2.0f);
        SetMusicVolume(entry.stream, effVol);
        SetMusicPitch(entry.stream, std::clamp(src.pitch, 0.25f, 3.0f));

        if (!entry.started && src.playOnStart) {
            PlayMusicStream(entry.stream);
            entry.started = true;
        }
        if (entry.started) {
            UpdateMusicStream(entry.stream);
        }
    });

    for (auto it = sceneSources_.begin(); it != sceneSources_.end();) {
        if (seen.count(it->first) == 0) {
            if (it->second.loaded) {
                StopMusicStream(it->second.stream);
                UnloadMusicStream(it->second.stream);
            }
            it = sceneSources_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace engine
