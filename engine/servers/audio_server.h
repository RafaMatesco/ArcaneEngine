#pragma once

#include "asset_manager.h"
#include <vector>

namespace engine {

struct SfxClip {
    SoundHandle handle{};
    float volume = 1.0f;
};

struct ProceduralToneDesc {
    const char* key = nullptr;
    float startFreq = 440.0f;
    float endFreq = 440.0f;
    float durationSec = 0.1f;
    float amplitude = 0.2f;
    float noiseMix = 0.0f;
};

// AudioServer (Low-Level Subsystem):
// Gerencia dispositivo de áudio, reprodução de SFX por Handle, síntese procedural de fallback e stream de BGM.
// 100% independente de regras ou enums da camada de jogo.
class AudioServer {
public:
    AudioServer() = default;
    ~AudioServer() { CloseDevice(); }

    AudioServer(const AudioServer&) = delete;
    AudioServer& operator=(const AudioServer&) = delete;

    void Init(AssetManager& assets);
    void ReleaseResources();
    void CloseDevice();

    bool IsReady() const { return ready_; }

    SfxClip LoadSfxOrProcedural(const char* relPath, float fileVolume, const ProceduralToneDesc& fallback);
    SfxClip CreateProceduralSfx(const ProceduralToneDesc& desc);

    void Play(const SfxClip& clip, float pitch = 1.0f);
    void PlayThrottled(const SfxClip& clip, double minIntervalSec, double& inOutLastTime, float pitch = 1.0f);

    void StartMusic(const char* relPath, float volume = 0.25f);
    void UpdateStreams();

    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return masterVolume_; }

private:
    SoundHandle GenerateTone(const ProceduralToneDesc& desc);

    AssetManager* assets_ = nullptr;
    std::vector<SoundHandle> ownedSfx_;
    MusicHandle activeBgm_{};
    float masterVolume_ = 0.8f;
    bool ready_ = false;
};

} // namespace engine
