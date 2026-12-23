#include "file_dialog.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <string>

namespace engine {

namespace {

std::wstring Utf8ToWide(const char* s) {
    if (!s || !s[0]) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

} // namespace

std::vector<std::filesystem::path> OpenFileDialog(const char* title, const char* filterDesc,
                                                  const char* filterPattern, bool allowMultiple) {
    std::vector<std::filesystem::path> results;

    // Buffer amplo para suportar seleção múltipla de dezenas de arquivos.
    std::wstring buf(32768, L'\0');

    const std::wstring wTitle = Utf8ToWide(title ? title : "Selecionar arquivos");
    const std::wstring wDesc = Utf8ToWide(filterDesc ? filterDesc : "Todos os arquivos");
    const std::wstring wPat = Utf8ToWide(filterPattern ? filterPattern : "*.*");

    // Formato Win32: "Desc\0Pattern\0Todos os arquivos (*.*)\0*.*\0\0"
    std::wstring filter;
    filter.append(wDesc);
    filter.push_back(L'\0');
    filter.append(wPat);
    filter.push_back(L'\0');
    filter.append(L"Todos os arquivos (*.*)");
    filter.push_back(L'\0');
    filter.append(L"*.*");
    filter.push_back(L'\0');
    filter.push_back(L'\0');

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = wTitle.c_str();
    // OFN_NOCHANGEDIR é obrigatório: evita que o diálogo altere o cwd e quebre caminhos relativos da engine.
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (allowMultiple) ofn.Flags |= OFN_ALLOWMULTISELECT;

    if (!GetOpenFileNameW(&ofn)) return results;

    // Quando múltiplos arquivos são escolhidos: "dir\0file1\0file2\0\0".
    // Quando apenas 1 arquivo é escolhido: "dir\\file1\0\0".
    const wchar_t* p = buf.c_str();
    std::filesystem::path first(p);
    p += first.native().size() + 1;

    if (*p == L'\0') {
        results.push_back(std::move(first));
    } else {
        while (*p != L'\0') {
            std::wstring name(p);
            results.push_back(first / name);
            p += name.size() + 1;
        }
    }
    return results;
}

} // namespace engine

#else

namespace engine {

std::vector<std::filesystem::path> OpenFileDialog(const char*, const char*, const char*, bool) {
    return {};
}

} // namespace engine

#endif
