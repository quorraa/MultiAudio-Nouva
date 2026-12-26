#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "dsp.hpp"
#include <filesystem>
#include <utility>

namespace nouva {
namespace fs = std::filesystem;

inline Time clockNow() {
    static const Time freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart / freq * sec + now.QuadPart % freq * sec / freq;
}

struct Handle {
    HANDLE value{};
    Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() { if (*this) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    operator HANDLE() const { return value; }
};

struct LoadResult {
    Settings settings;
    wstring notice;
    bool writable = true;
    bool fresh = false;
};

fs::path localFolder();
LoadResult loadSettings(const fs::path& file, const fs::path& legacy = {});
bool saveSettings(const fs::path& file, const Settings& settings, wstring& error);
bool writeText(const fs::path& file, const wstring& contents, wstring& error);
wstring errorText(HRESULT code);
wstring timeText();
}
