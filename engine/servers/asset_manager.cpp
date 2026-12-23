#include "asset_manager.h"
#include "rlgl.h"

namespace engine {

namespace {

std::string NormalizeSlashes(std::string s) {
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    return s;
}

void LogMissing(const char* kind, const char* rel, bool optional) {
    TraceLog(optional ? LOG_INFO : LOG_WARNING, "[AssetManager] %s nao encontrado: %s", kind, rel);
}

Shader DefaultShader() {
    Shader s{};
    s.id = rlGetShaderIdDefault();
    s.locs = rlGetShaderLocsDefault();
    return s;
}

} // namespace

void AssetManager::Init() {
    if (initialized_) return;
    searchRoots_.clear();
    searchRoots_.push_back("");
    searchRoots_.push_back("../../");
    const char* appDir = GetApplicationDirectory();
    if (appDir && appDir[0] != '\0') {
        const std::string base = NormalizeSlashes(appDir);
        searchRoots_.push_back(base);
        searchRoots_.push_back(base + "../../");
    }
    initialized_ = true;
}

std::string AssetManager::ResolvePath(const char* relPath) {
    if (!relPath || relPath[0] == '\0') return {};
    if (!initialized_) Init();

    const std::string key = NormalizeSlashes(relPath);
    auto cached = resolveCache_.find(key);
    if (cached != resolveCache_.end()) return cached->second;

    std::string found;
    for (const std::string& root : searchRoots_) {
        const std::string candidate = root + key;
        if (FileExists(candidate.c_str())) {
            found = candidate;
            break;
        }
    }
    resolveCache_.emplace(key, found);
    return found;
}

// ---------------------------------------------------------------- Modelos

ModelHandle AssetManager::LoadModel(const char* relPath) {
    const std::string key = NormalizeSlashes(relPath);
    if (ModelHandle h = models_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(relPath);
    if (path.empty()) {
        LogMissing("Modelo", relPath, false);
        return {};
    }
    Model m = ::LoadModel(path.c_str());
    bool hasValidGeometry = (m.meshCount > 0 && m.meshes != nullptr);
    if (hasValidGeometry) {
        bool anyVerts = false;
        for (int i = 0; i < m.meshCount; ++i) {
            if (m.meshes[i].vertexCount > 0 && m.meshes[i].vertices != nullptr) {
                anyVerts = true;
            } else if (m.meshes[i].vertexCount > 0 && m.meshes[i].vertices == nullptr) {
                hasValidGeometry = false;
                break;
            }
        }
        if (!anyVerts) hasValidGeometry = false;
    }
    if (!hasValidGeometry) {
        TraceLog(LOG_WARNING, "[AssetManager] Modelo inválido ou incompleto (buffers ausentes?): %s", path.c_str());
        ::UnloadModel(m);
        return {};
    }
    return models_.Insert(key, ModelAsset{ m, false });
}

void AssetManager::ApplyShader(ModelHandle model, ShaderHandle shader) {
    ModelAsset* a = models_.Get(model);
    Shader* s = shaders_.Get(shader);
    if (!a || !s) return;
    for (int i = 0; i < a->model.materialCount; ++i) {
        a->model.materials[i].shader = *s;
    }
    a->sharedShader = true;
}

void AssetManager::Release(ModelHandle h) {
    models_.Release(h, [](ModelAsset& a) {
        if (a.sharedShader) {
            // UnloadMaterial() descarta o shader do material: desanexa o shader compartilhado antes.
            for (int i = 0; i < a.model.materialCount; ++i) {
                a.model.materials[i].shader = DefaultShader();
            }
        }
        ::UnloadModel(a.model);
    });
}

// ---------------------------------------------------------------- Texturas

TextureHandle AssetManager::LoadTexture(const char* relPath, bool optional) {
    const std::string key = NormalizeSlashes(relPath);
    if (TextureHandle h = textures_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(relPath);
    if (path.empty()) {
        LogMissing("Textura", relPath, optional);
        return {};
    }
    Texture2D t = ::LoadTexture(path.c_str());
    if (t.id == 0) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao carregar textura: %s", path.c_str());
        return {};
    }
    return textures_.Insert(key, t);
}

void AssetManager::Release(TextureHandle h) {
    textures_.Release(h, [](Texture2D& t) { if (t.id > 0) ::UnloadTexture(t); });
}

// ---------------------------------------------------------------- Sons / Músicas

SoundHandle AssetManager::LoadSound(const char* relPath, bool optional) {
    const std::string key = NormalizeSlashes(relPath);
    if (SoundHandle h = sounds_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(relPath);
    if (path.empty()) {
        LogMissing("Som", relPath, optional);
        return {};
    }
    Sound s = ::LoadSound(path.c_str());
    if (s.frameCount == 0) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao carregar som: %s", path.c_str());
        return {};
    }
    return sounds_.Insert(key, s);
}

SoundHandle AssetManager::CreateSound(const std::string& key, const short* samples, unsigned frameCount,
                                      unsigned sampleRate, unsigned channels) {
    const std::string fullKey = "proc:" + key;
    if (SoundHandle h = sounds_.Acquire(fullKey); h.IsValid()) return h;
    if (!samples || frameCount == 0) return {};

    Wave wave{};
    wave.frameCount = frameCount;
    wave.sampleRate = sampleRate;
    wave.sampleSize = 16;
    wave.channels = channels;
    wave.data = const_cast<short*>(samples); // LoadSoundFromWave copia os dados
    Sound s = ::LoadSoundFromWave(wave);
    if (s.frameCount == 0) return {};
    return sounds_.Insert(fullKey, s);
}

void AssetManager::Release(SoundHandle h) {
    sounds_.Release(h, [](Sound& s) {
        if (s.frameCount > 0 && IsAudioDeviceReady()) ::UnloadSound(s);
    });
}

MusicHandle AssetManager::LoadMusic(const char* relPath, bool optional) {
    const std::string key = NormalizeSlashes(relPath);
    if (MusicHandle h = music_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(relPath);
    if (path.empty()) {
        LogMissing("Musica", relPath, optional);
        return {};
    }
    Music m = ::LoadMusicStream(path.c_str());
    if (m.frameCount == 0) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao carregar musica: %s", path.c_str());
        return {};
    }
    return music_.Insert(key, m);
}

void AssetManager::Release(MusicHandle h) {
    music_.Release(h, [](Music& m) {
        if (m.frameCount > 0 && IsAudioDeviceReady()) {
            ::StopMusicStream(m);
            ::UnloadMusicStream(m);
        }
    });
}

// ---------------------------------------------------------------- Fontes

FontHandle AssetManager::LoadFont(const char* pathOrRel, int baseSize, int glyphCount, bool optional) {
    const std::string key = NormalizeSlashes(pathOrRel) + "#" + std::to_string(baseSize);
    if (FontHandle h = fonts_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(pathOrRel);
    if (path.empty()) {
        LogMissing("Fonte", pathOrRel, optional);
        return {};
    }
    Font f = ::LoadFontEx(path.c_str(), baseSize, nullptr, glyphCount);
    // raylib devolve a fonte padrão quando o carregamento falha: trate como erro.
    if (f.texture.id == 0 || f.texture.id == GetFontDefault().texture.id) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao carregar fonte: %s", path.c_str());
        return {};
    }
    GenTextureMipmaps(&f.texture);
    SetTextureFilter(f.texture, TEXTURE_FILTER_TRILINEAR);
    return fonts_.Insert(key, f);
}

void AssetManager::Release(FontHandle h) {
    fonts_.Release(h, [](Font& f) { if (f.texture.id > 0) ::UnloadFont(f); });
}

// ---------------------------------------------------------------- Shaders

ShaderHandle AssetManager::LoadShaderFromSource(const std::string& key, const char* vertexSrc,
                                                const char* fragmentSrc) {
    const std::string fullKey = "shader:" + key;
    if (ShaderHandle h = shaders_.Acquire(fullKey); h.IsValid()) return h;

    Shader s = ::LoadShaderFromMemory(vertexSrc, fragmentSrc);
    // raylib cai no shader padrão quando a compilação falha: trate como erro.
    if (s.id == 0 || s.id == rlGetShaderIdDefault()) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao compilar shader: %s", key.c_str());
        return {};
    }
    return shaders_.Insert(fullKey, s);
}

void AssetManager::Release(ShaderHandle h) {
    shaders_.Release(h, [](Shader& s) {
        if (s.id != 0 && s.id != rlGetShaderIdDefault()) ::UnloadShader(s);
    });
}

// ---------------------------------------------------------------- Animações

AnimationSetHandle AssetManager::LoadAnimations(const char* relPath) {
    const std::string key = NormalizeSlashes(relPath);
    if (AnimationSetHandle h = animations_.Acquire(key); h.IsValid()) return h;

    const std::string path = ResolvePath(relPath);
    if (path.empty()) {
        LogMissing("Animacoes", relPath, false);
        return {};
    }
    int count = 0;
    ModelAnimation* anims = ::LoadModelAnimations(path.c_str(), &count);
    if (!anims || count <= 0) {
        TraceLog(LOG_WARNING, "[AssetManager] Falha ao carregar animacoes: %s", path.c_str());
        return {};
    }
    return animations_.Insert(key, AnimationSetAsset{ anims, count });
}

void AssetManager::Release(AnimationSetHandle h) {
    animations_.Release(h, [](AnimationSetAsset& a) {
        if (a.anims) ::UnloadModelAnimations(a.anims, a.count);
    });
}

// ---------------------------------------------------------------- Ciclo de vida

void AssetManager::UnloadAll() {
    // Ordem: consumidores (modelos) antes dos recursos que eles referenciam (shaders).
    models_.Clear([](ModelAsset& a) {
        if (a.sharedShader) {
            for (int i = 0; i < a.model.materialCount; ++i) {
                a.model.materials[i].shader = DefaultShader();
            }
        }
        ::UnloadModel(a.model);
    });
    animations_.Clear([](AnimationSetAsset& a) { if (a.anims) ::UnloadModelAnimations(a.anims, a.count); });
    textures_.Clear([](Texture2D& t) { if (t.id > 0) ::UnloadTexture(t); });
    fonts_.Clear([](Font& f) { if (f.texture.id > 0) ::UnloadFont(f); });
    shaders_.Clear([](Shader& s) {
        if (s.id != 0 && s.id != rlGetShaderIdDefault()) ::UnloadShader(s);
    });
    music_.Clear([](Music& m) {
        if (m.frameCount > 0 && IsAudioDeviceReady()) {
            ::StopMusicStream(m);
            ::UnloadMusicStream(m);
        }
    });
    sounds_.Clear([](Sound& s) {
        if (s.frameCount > 0 && IsAudioDeviceReady()) ::UnloadSound(s);
    });
}

AssetStats AssetManager::GetStats() const {
    AssetStats st;
    st.models = models_.Count();
    st.textures = textures_.Count();
    st.sounds = sounds_.Count();
    st.music = music_.Count();
    st.fonts = fonts_.Count();
    st.shaders = shaders_.Count();
    st.animationSets = animations_.Count();
    return st;
}

} // namespace engine
