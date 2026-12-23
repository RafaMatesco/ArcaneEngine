#pragma once

#include <cstddef>
#include <deque>
#include <string>
#include <utility>

namespace editor {

// Estado restaurável do editor: cena serializada + seleção (ordinal da entidade na ordem da cena, -1 = nenhuma).
struct EditorState {
    std::string json;
    int selection = -1;
};

// Undo/redo por snapshots da cena (JSON compacto).
// Por que snapshots no v0: correto por construção para QUALQUER componente registrado (nenhum comando reversível
// por tipo para manter) e barato de usar. O custo é por edição CONFIRMADA (soltar o mouse), nunca por frame.
// Orçamento de memória + profundidade limitados evitam crescimento sem controle em cenas grandes.
// Evolução prevista: trocar por deltas por componente se cenas passarem de alguns MB.
class UndoStack {
public:
    static constexpr size_t kMaxDepth = 128;
    static constexpr size_t kMaxBytes = 64u * 1024u * 1024u;

    void Clear() {
        undo_.clear();
        redo_.clear();
        bytes_ = 0;
    }

    // Registra o estado ANTERIOR a uma edição já confirmada. Invalida o redo.
    void Push(EditorState before) {
        DropRedo();
        bytes_ += before.json.size();
        undo_.push_back(std::move(before));
        Trim();
    }

    bool CanUndo() const { return !undo_.empty(); }
    bool CanRedo() const { return !redo_.empty(); }

    // current = estado atual; recebe o estado a restaurar. false se não há histórico.
    bool Undo(EditorState& current) {
        if (undo_.empty()) return false;
        bytes_ += current.json.size();
        redo_.push_back(std::move(current));
        current = std::move(undo_.back());
        bytes_ -= current.json.size();
        undo_.pop_back();
        return true;
    }

    bool Redo(EditorState& current) {
        if (redo_.empty()) return false;
        bytes_ += current.json.size();
        undo_.push_back(std::move(current));
        current = std::move(redo_.back());
        bytes_ -= current.json.size();
        redo_.pop_back();
        Trim();
        return true;
    }

    size_t UndoCount() const { return undo_.size(); }
    size_t RedoCount() const { return redo_.size(); }
    size_t Bytes() const { return bytes_; }

private:
    void DropRedo() {
        for (const auto& s : redo_) bytes_ -= s.json.size();
        redo_.clear();
    }
    void Trim() {
        while (!undo_.empty() && (undo_.size() > kMaxDepth || bytes_ > kMaxBytes)) {
            bytes_ -= undo_.front().json.size();
            undo_.pop_front();
        }
    }

    std::deque<EditorState> undo_;
    std::deque<EditorState> redo_;
    size_t bytes_ = 0;
};

} // namespace editor
