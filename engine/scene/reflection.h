#pragma once

#include "../assets/asset_guid.h"
#include "scene.h"

#include "raylib.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace engine {

// Reflexão leve e explícita: cada componente registra suas propriedades
// editáveis manualmente. Alimenta Inspector e serialização, sem macros, sem
// RTTI e sem parser de código.

enum class PropType : uint8_t {
  Bool,
  Int,
  Float,
  Vec3,
  Color,
  String,
  Asset,
  EntityRef
};

struct PropInfo {
  std::string name;
  PropType type = PropType::Float;
  size_t offset = 0;
  float min = 0.0f; // dicas de UI (Float/Int); min==max => sem limite
  float max = 0.0f;

  template <typename T> T &As(void *base) const {
    return *reinterpret_cast<T *>(static_cast<char *>(base) + offset);
  }
  template <typename T> const T &As(const void *base) const {
    return *reinterpret_cast<const T *>(static_cast<const char *>(base) +
                                        offset);
  }
};

struct TypeInfo {
  std::string name;
  size_t size = 0;
  std::vector<PropInfo> props;

  // Operações type-erased (ponteiros de função: sem alocação, sem
  // std::function).
  void *(*add)(Scene &, Entity) = nullptr;
  void *(*get)(Scene &, Entity) = nullptr;
  const void *(*getConst)(const Scene &, Entity) = nullptr;
  void (*remove)(Scene &, Entity) = nullptr;
};

template <typename T> class TypeBuilder {
public:
  explicit TypeBuilder(TypeInfo &info) : info_(info) {}

  TypeBuilder &AddBool(const char *n, bool T::*m) {
    return Push(n, PropType::Bool, Offset(m));
  }
  TypeBuilder &AddInt(const char *n, int T::*m, float min = 0, float max = 0) {
    return Push(n, PropType::Int, Offset(m), min, max);
  }
  TypeBuilder &AddFloat(const char *n, float T::*m, float min = 0,
                        float max = 0) {
    return Push(n, PropType::Float, Offset(m), min, max);
  }
  TypeBuilder &AddVec3(const char *n, Vector3 T::*m) {
    return Push(n, PropType::Vec3, Offset(m));
  }
  TypeBuilder &AddColor(const char *n, ::Color T::*m) {
    return Push(n, PropType::Color, Offset(m));
  }
  TypeBuilder &AddString(const char *n, std::string T::*m) {
    return Push(n, PropType::String, Offset(m));
  }
  TypeBuilder &AddAsset(const char *n, AssetGuid T::*m) {
    return Push(n, PropType::Asset, Offset(m));
  }
  TypeBuilder &AddEntityRef(const char *n, Entity T::*m) {
    return Push(n, PropType::EntityRef, Offset(m));
  }

private:
  template <typename M> static size_t Offset(M T::*m) {
    // Offset medido numa instância real e estática (sem aritmética sobre
    // nullptr); válido para tipos não polimórficos.
    static const T dummy{};
    return static_cast<size_t>(reinterpret_cast<const char *>(&(dummy.*m)) -
                               reinterpret_cast<const char *>(&dummy));
  }

  TypeBuilder &Push(const char *n, PropType t, size_t off, float mn = 0,
                    float mx = 0) {
    info_.props.push_back(PropInfo{n, t, off, mn, mx});
    return *this;
  }

  TypeInfo &info_;
};

// Registro de tipos de componente. Instância própria (sem global mutável): o
// dono (jogo/editor) a cria e passa adiante.
class TypeRegistry {
public:
  template <typename T> TypeBuilder<T> Register(const char *name) {
    static_assert(!std::is_polymorphic_v<T>,
                  "Componente reflexivo não pode ter funções virtuais (offsets "
                  "de membro).");
    static_assert(std::is_default_constructible_v<T>,
                  "Componente reflexivo precisa de construtor padrão.");

    TypeInfo *info = FindMutable(name);
    if (!info) {
      types_.push_back(std::make_unique<TypeInfo>());
      info = types_.back().get();
    }
    info->name = name;
    info->size = sizeof(T);
    info->props.clear();
    info->add = [](Scene &s, Entity e) -> void * { return s.Add<T>(e); };
    info->get = [](Scene &s, Entity e) -> void * { return s.Get<T>(e); };
    info->getConst = [](const Scene &s, Entity e) -> const void * {
      return s.Get<T>(e);
    };
    info->remove = [](Scene &s, Entity e) { s.Remove<T>(e); };
    return TypeBuilder<T>(*info);
  }

  const TypeInfo *Find(std::string_view name) const {
    for (const auto &t : types_) {
      if (t->name == name)
        return t.get();
    }
    return nullptr;
  }

  size_t Count() const { return types_.size(); }
  const TypeInfo &At(size_t i) const { return *types_[i]; }

private:
  TypeInfo *FindMutable(std::string_view name) {
    for (auto &t : types_) {
      if (t->name == name)
        return t.get();
    }
    return nullptr;
  }

  std::vector<std::unique_ptr<TypeInfo>>
      types_; // unique_ptr: TypeInfo* estável após novos registros
};

} // namespace engine
