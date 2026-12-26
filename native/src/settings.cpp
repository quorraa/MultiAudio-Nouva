#include "platform.hpp"
#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <fstream>

namespace nouva {
using namespace winrt::Windows::Data::Json;
namespace {
constexpr std::array<const wchar_t*, 6> types{L"auto", L"speaker", L"bookshelf", L"soundbar", L"portable", L"headphones"};
Icon kindFor(const wstring& s) {
    for (size_t i = 1; i < types.size(); ++i)
        if (_wcsicmp(s.c_str(), types[i]) == 0) return Icon(i);
    return Icon::Auto;
}

wstring trim(wstring value) {
    while (!value.empty() && iswspace(value.back())) value.pop_back();
    auto i = value.find_first_not_of(L" \t\r\n");
    return i == wstring::npos ? L"" : value.substr(i);
}

wstring str(const JsonObject& o, const wchar_t* key) {
    auto value = o.TryLookup(key);
    return value && value.ValueType() == JsonValueType::String
        ? wstring(value.GetString()) : wstring();
}

int number(const JsonObject& o, const wchar_t* key, int defaultValue) {
    auto value = o.GetNamedNumber(key, defaultValue);
    return std::isfinite(value) ? int(std::lround(std::clamp(value, -100000., 100000.))) : defaultValue;
}

Settings parse(const JsonObject& root, bool legacy) {
    Settings s;
    if (!legacy && (number(root, L"Schema", 0) != 1 || !root.HasKey(L"Outputs")))
        throw std::runtime_error("Unsupported settings format");
    s.input = legacy ? (root.GetNamedBoolean(L"UseTestTone", false) ? Input::Tone : Input::Capture)
                     : Input(number(root, L"Input", 0));
    s.source = str(root, L"InputDeviceId");
    s.microphone = str(root, L"CalibrationInputDeviceId");
    s.master = number(root, L"MasterVolumePercent", s.master);
    s.profile = Profile(number(root, L"BufferProfile", int(s.profile)));
    s.videoTrim = number(root, L"VideoTrim", s.videoTrim);
    s.videoManual = number(root, L"VideoManual", s.videoManual);
    s.videoAuto = root.GetNamedBoolean(L"VideoAuto", true);
    s.pin = root.GetNamedBoolean(L"Pin", false);
    s.setupPending = !legacy && root.GetNamedBoolean(L"SetupPending", false);
    if (root.HasKey(L"DeviceProfiles")) {
        for (auto pair : root.GetNamedObject(L"DeviceProfiles")) {
            auto label = pair.Value().GetObject();
            s.labels.emplace(wstring(pair.Key()), Label{trim(str(label, L"Alias")),
                             kindFor(str(label, L"IconType")), str(label, L"LastName")});
        }
    }
    for (auto value : root.GetNamedArray(L"Outputs")) {
        auto entry = value.GetObject();
        Route route;
        route.id = str(entry, L"DeviceId");
        route.gain = number(entry, L"VolumePercent", route.gain);
        route.delayMs = number(entry, L"DelayMilliseconds", 0);
        route.measuredMs = number(entry, L"MeasuredMilliseconds", -1);
        route.muted = entry.GetNamedBoolean(L"Muted", false);
        if (entry.GetNamedBoolean(L"IsTimingMaster", false)) s.reference = route.id;
        if (!route.id.empty()) s.routes.push_back(route);
    }
    normalize(s);
    return s;
}

JsonObject build(const Settings& s) {
    JsonObject root;
    root.SetNamedValue(L"Schema", JsonValue::CreateNumberValue(1));
    root.SetNamedValue(L"Input", JsonValue::CreateNumberValue(int(s.input)));
    root.SetNamedValue(L"InputDeviceId", JsonValue::CreateStringValue(s.source));
    root.SetNamedValue(L"CalibrationInputDeviceId", JsonValue::CreateStringValue(s.microphone));
    root.SetNamedValue(L"MasterVolumePercent", JsonValue::CreateNumberValue(s.master));
    root.SetNamedValue(L"BufferProfile", JsonValue::CreateNumberValue(int(s.profile)));
    root.SetNamedValue(L"VideoTrim", JsonValue::CreateNumberValue(s.videoTrim));
    root.SetNamedValue(L"VideoManual", JsonValue::CreateNumberValue(s.videoManual));
    root.SetNamedValue(L"VideoAuto", JsonValue::CreateBooleanValue(s.videoAuto));
    root.SetNamedValue(L"Pin", JsonValue::CreateBooleanValue(s.pin));
    root.SetNamedValue(L"SetupPending", JsonValue::CreateBooleanValue(s.setupPending));
    JsonArray outputs;
    for (const auto& r : s.routes) {
        JsonObject entry;
        entry.SetNamedValue(L"DeviceId", JsonValue::CreateStringValue(r.id));
        entry.SetNamedValue(L"VolumePercent", JsonValue::CreateNumberValue(r.gain));
        entry.SetNamedValue(L"DelayMilliseconds", JsonValue::CreateNumberValue(r.delayMs));
        entry.SetNamedValue(L"MeasuredMilliseconds", JsonValue::CreateNumberValue(r.measuredMs));
        entry.SetNamedValue(L"IsTimingMaster", JsonValue::CreateBooleanValue(r.id == s.reference));
        entry.SetNamedValue(L"Muted", JsonValue::CreateBooleanValue(r.muted));
        outputs.Append(entry);
    }
    root.SetNamedValue(L"Outputs", outputs);
    JsonObject labels;
    for (const auto& [id, label] : s.labels) {
        JsonObject entry;
        entry.SetNamedValue(L"Alias", JsonValue::CreateStringValue(label.alias));
        entry.SetNamedValue(L"IconType", JsonValue::CreateStringValue(types[size_t(label.kind)]));
        entry.SetNamedValue(L"LastName", JsonValue::CreateStringValue(label.lastName));
        labels.SetNamedValue(id, entry);
    }
    root.SetNamedValue(L"DeviceProfiles", labels);
    return root;
}
}

fs::path localFolder() {
    PWSTR raw = nullptr;
    winrt::check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw));
    fs::path path(raw);
    CoTaskMemFree(raw);
    return path;
}

LoadResult loadSettings(const fs::path& file, const fs::path& legacy) {
    LoadResult result;
    bool importing = false;
    try {
        auto src = file;
        if (!fs::exists(file)) {
            result.fresh = true;
            result.settings.setupPending = true;
            if (legacy.empty() || !fs::exists(legacy)) return result;
            importing = true;
            src = legacy;
        }
        if (fs::file_size(src) > 2 * 1024 * 1024) throw std::runtime_error("Settings too large");
        std::ifstream stream(src, std::ios::binary);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        std::string bytes(size_t(fs::file_size(src)), '\0');
        stream.read(bytes.data(), std::streamsize(bytes.size()));
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
        result.settings = parse(JsonObject::Parse(winrt::to_hstring(bytes)), importing);
        if (importing) {
            const auto& s = result.settings;
            result.settings.setupPending = s.routes.empty() || (s.input != Input::Tone && s.source.empty());
            result.notice = L"Imported Astra settings. Your original file is unchanged.";
        }
    } catch (...) {
        result.writable = importing;
        result.notice = importing ? L"Astra settings unavailable. Set up your devices here."
                                  : L"Settings unreadable. Saving disabled to protect the original file.";
    }
    return result;
}

bool writeText(const fs::path& file, const wstring& contents, wstring& error) {
    auto temp = file;
    temp += L".tmp";
    try {
        if (!file.parent_path().empty()) fs::create_directories(file.parent_path());
        auto bytes = winrt::to_string(contents);
        {
            Handle handle(CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!handle) winrt::throw_last_error();
            DWORD written{};
            if (!WriteFile(handle, bytes.data(), DWORD(bytes.size()), &written, nullptr) ||
                written != bytes.size() || !FlushFileBuffers(handle)) winrt::throw_last_error();
        }
        if (!MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING))
            winrt::throw_last_error();
        error.clear();
        return true;
    } catch (...) {
        DeleteFileW(temp.c_str());
        error = L"Could not save " + file.filename().wstring() + L". Check the folder and free space.";
        return false;
    }
}

bool saveSettings(const fs::path& file, const Settings& settings, wstring& error) {
    try {
        auto copy = settings;
        normalize(copy);
        return writeText(file, wstring(build(copy).Stringify()), error);
    } catch (...) {
        error = L"Could not encode settings. Check any custom speaker names.";
        return false;
    }
}

wstring errorText(HRESULT code) {
    wchar_t text[300]{};
    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                       DWORD(code), 0, text, DWORD(std::size(text)), nullptr)) return trim(text);
    swprintf_s(text, L"Windows error 0x%08X", unsigned(code));
    return text;
}

wstring timeText() {
    SYSTEMTIME time;
    GetLocalTime(&time);
    wchar_t text[16]{};
    swprintf_s(text, L"%02d:%02d:%02d", time.wHour, time.wMinute, time.wSecond);
    return text;
}
}
