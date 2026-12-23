#pragma once

#include "raylib.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine {

// Identificador opaco (RID) para um recurso gerenciado pelo AssetManager.
// generation == 0 significa "inválido"; handles obsoletos (use-after-release) são rejeitados
// porque a geração do slot é incrementada a cada liberação.
template <typename Tag>
struct Handle {
    uint32_t index = 0;
    uint32_t generation = 0;

    bool IsValid() const { return generation != 0; }
    bool operator==(const Handle&) const = default;
};

struct ModelTag {};
struct TextureTag {};
struct SoundTag {};
struct MusicTag {};
struct FontTag {};
struct ShaderTag {};
struct AnimationSetTag {};

using ModelHandle        = Handle<ModelTag>;
using TextureHandle      = Handle<TextureTag>;
using SoundHandle        = Handle<SoundTag>;
using MusicHandle        = Handle<MusicTag>;
using FontHandle         = Handle<FontTag>;
using ShaderHandle       = Handle<ShaderTag>;
using AnimationSetHandle = Handle<AnimationSetTag>;

struct ModelAsset {
    Model model{};
    bool sharedShader = false; // materiais apontam para um shader pertencente a outro asset
};

struct AnimationSetAsset {
    ModelAnimation* anims = nullptr;
    int count = 0;
};

struct AssetStats {
    size_t models = 0;
    size_t textures = 0;
    size_t sounds = 0;
    size_t music = 0;
    size_t fonts = 0;
    size_t shaders = 0;
    size_t animationSets = 0;
};

namespace detail {

// Pool com slots estáveis em memória (std::deque), cache por chave e contagem de referências.
template <typename Tag, typename T>
class AssetPool {
public:
    using H = Handle<Tag>;

    // Cache hit: incrementa a contagem de referências e devolve o handle existente.
    H Acquire(const std::string& key) {
        auto it = lookup_.find(key);
        if (it == lookup_.end()) return {};
        Slot& s = slots_[it->second];
        ++s.refCount;
        return H{ it->second, s.generation };
    }

    H Insert(const std::string& key, T asset) {
        uint32_t idx = 0;
        if (!free_.empty()) {
            idx = free_.back();
            free_.pop_back();
        } else {
            idx = static_cast<uint32_t>(slots_.size());
            slots_.emplace_back();
        }
        Slot& s = slots_[idx];
        s.asset = std::move(asset);
        s.key = key;
        s.refCount = 1;
        s.alive = true;
        lookup_[key] = idx;
        return H{ idx, s.generation };
    }

    // Ponteiro estável enquanto o handle estiver vivo (deque não realoca elementos existentes).
    T* Get(H h) {
        Slot* s = Resolve(h);
        return s ? &s->asset : nullptr;
    }

    template <typename Unload>
    bool Release(H h, Unload&& unload) {
        Slot* s = Resolve(h);
        if (!s) return false;
        if (--s->refCount > 0) return false;
        Destroy(h.index, unload);
        return true;
    }

    template <typename Unload>
    void Clear(Unload&& unload) {
        for (uint32_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive) Destroy(i, unload);
        }
    }

    size_t Count() const { return slots_.size() - free_.size(); }

private:
    struct Slot {
        T asset{};
        std::string key;
        uint32_t generation = 1;
        uint32_t refCount = 0;
        bool alive = false;
    };

    Slot* Resolve(H h) {
        if (!h.IsValid() || h.index >= slots_.size()) return nullptr;
        Slot& s = slots_[h.index];
        return (s.alive && s.generation == h.generation) ? &s : nullptr;
    }

    template <typename Unload>
    void Destroy(uint32_t idx, Unload& unload) {
        Slot& s = slots_[idx];
        unload(s.asset);
        s.asset = T{};
        lookup_.erase(s.key);
        s.key.clear();
        s.alive = false;
        s.refCount = 0;
        if (++s.generation == 0) s.generation = 1;
        free_.push_back(idx);
    }

    std::deque<Slot> slots_;
    std::vector<uint32_t> free_;
    std::unordered_map<std::string, uint32_t> lookup_;
};

} // namespace detail

// AssetManager (Server de recursos): único ponto de resolução de caminhos, cache e ciclo de vida
// de modelos, texturas, sons, músicas, fontes, shaders e conjuntos de animação.
// Sistemas de alto nível guardam apenas Handles; todo I/O de disco ocorre em Load*() (fase de init/loading),
// nunca no loop principal.
//
// Observação: recursos carregados com a mesma chave são COMPARTILHADOS (refcount). Quem precisar de
// uma instância mutável própria deve usar um caminho/variante distinto.
class AssetManager {
public:
    AssetManager() = default;
    ~AssetManager() { UnloadAll(); }
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    // Monta as raízes de busca (cwd, ../../, diretório do executável). Requer apenas raylib (não exige janela).
    void Init();

    // Libera tudo. Deve ser chamado com o contexto gráfico/áudio ainda vivos (o EngineLoop garante).
    void UnloadAll();

    // Resolve um caminho relativo de asset; devolve string vazia se não existir. Resultado em cache.
    std::string ResolvePath(const char* relPath);

    // --- Modelos ---
    ModelHandle LoadModel(const char* relPath);
    Model* GetModel(ModelHandle h) {
        ModelAsset* a = models_.Get(h);
        return a ? &a->model : nullptr;
    }
    // Aplica um shader compartilhado a todos os materiais do modelo (desanexado com segurança no unload).
    void ApplyShader(ModelHandle model, ShaderHandle shader);
    void Release(ModelHandle h);

    // --- Texturas ---
    TextureHandle LoadTexture(const char* relPath, bool optional = false);
    Texture2D* GetTexture(TextureHandle h) { return textures_.Get(h); }
    void Release(TextureHandle h);

    // --- Sons / Músicas ---
    SoundHandle LoadSound(const char* relPath, bool optional = false);
    // Som procedural (PCM 16-bit). Os dados são copiados; a chave identifica o recurso no cache.
    SoundHandle CreateSound(const std::string& key, const short* samples, unsigned frameCount,
                            unsigned sampleRate, unsigned channels = 1);
    Sound* GetSound(SoundHandle h) { return sounds_.Get(h); }
    void Release(SoundHandle h);

    MusicHandle LoadMusic(const char* relPath, bool optional = false);
    Music* GetMusic(MusicHandle h) { return music_.Get(h); }
    void Release(MusicHandle h);

    // --- Fontes (com mipmaps + filtro trilinear) ---
    FontHandle LoadFont(const char* pathOrRel, int baseSize, int glyphCount = 250, bool optional = false);
    Font* GetFont(FontHandle h) { return fonts_.Get(h); }
    void Release(FontHandle h);

    // --- Shaders ---
    ShaderHandle LoadShaderFromSource(const std::string& key, const char* vertexSrc, const char* fragmentSrc);
    Shader* GetShader(ShaderHandle h) { return shaders_.Get(h); }
    void Release(ShaderHandle h);

    // --- Conjuntos de animação (glTF/GLB) ---
    AnimationSetHandle LoadAnimations(const char* relPath);
    const ModelAnimation* GetAnimations(AnimationSetHandle h, int& outCount) {
        AnimationSetAsset* a = animations_.Get(h);
        outCount = a ? a->count : 0;
        return a ? a->anims : nullptr;
    }
    void Release(AnimationSetHandle h);

    AssetStats GetStats() const;

private:
    detail::AssetPool<ModelTag, ModelAsset> models_;
    detail::AssetPool<TextureTag, Texture2D> textures_;
    detail::AssetPool<SoundTag, Sound> sounds_;
    detail::AssetPool<MusicTag, Music> music_;
    detail::AssetPool<FontTag, Font> fonts_;
    detail::AssetPool<ShaderTag, Shader> shaders_;
    detail::AssetPool<AnimationSetTag, AnimationSetAsset> animations_;

    std::vector<std::string> searchRoots_;
    std::unordered_map<std::string, std::string> resolveCache_;
    bool initialized_ = false;
};

} // namespace engine
