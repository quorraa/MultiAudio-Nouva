#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace nouva {
using std::wstring;
using Id = std::wstring;

constexpr int maxDelayMs = 2000;
constexpr int maxVideoMs = 3000;
constexpr int maxRoutes = 32;
constexpr int voiceCount = 4;
constexpr int sampleHz = 48000;
constexpr std::array<double, voiceCount> pitches = {700, 1400, 2800, 4200};

enum class Input { Capture, Loopback, Tone };
enum class Profile { Live, Music, Resilient };
enum class SyncMode { Off, Monitor, Align };
enum class Icon { Auto, Speaker, Pair, Soundbar, Portable, Headphones };

struct Device {
    Id id;
    wstring name;
    bool output = false;
    bool active = false;
    bool preferred = false;
    Icon kind = Icon::Auto;
};

struct Route {
    Id id;
    int gain = 80;
    int delayMs = 0;
    bool muted = false;
    bool solo = false;
    int measuredMs = -1; // Estimated residual beyond the software delay, from an explicit mic check.
    bool operator==(const Route&) const = default;
};

struct Label {
    wstring alias;
    Icon kind = Icon::Auto;
    wstring lastName;
    bool operator==(const Label&) const = default;
};

struct Settings {
    Input input = Input::Capture;
    Id source;
    Id microphone;
    Id reference;
    std::vector<Route> routes;
    std::map<Id, Label> labels;
    int master = 65;
    Profile profile = Profile::Music;
    int videoTrim = 0;
    int videoManual = 130;
    bool videoAuto = true;
    bool pin = false;
    bool setupPending = false;
    bool operator==(const Settings&) const = default;
};

inline auto routeById(auto& routes, const Id& id) {
    return std::find_if(routes.begin(), routes.end(), [&](const auto& route) { return route.id == id; });
}

inline const Device* findDevice(const std::vector<Device>& devices, const Id& id) {
    auto it = routeById(devices, id);
    return it == devices.end() ? nullptr : &*it;
}

inline wstring labelOf(const Settings& s, const std::vector<Device>& devices, const Id& id) {
    auto it = s.labels.find(id);
    if (it != s.labels.end() && !it->second.alias.empty()) return it->second.alias;
    auto* device = findDevice(devices, id);
    if (device) return device->name;
    if (it != s.labels.end() && !it->second.lastName.empty()) return it->second.lastName;
    return id.empty() ? L"Choose a device" : L"Missing device";
}

inline bool isFeedback(const Settings& s, const Id& id) {
    return s.input == Input::Loopback && s.source == id && !id.empty();
}

inline bool cablePair(const wstring& input, const wstring& output) {
    if (input == output && input.find(L"(Virtual Audio Cable)") != wstring::npos) return true;
    if (!input.starts_with(L"CABLE")) return false;
    auto marker = input.find(L" Output (VB-Audio");
    if (marker == wstring::npos) return false;
    const auto base = input.substr(0, marker);
    const auto suffix = input.substr(marker + 7);
    return base + L" Input" + suffix == output || base + L" In 16ch" + suffix == output;
}

// Cable ends have different endpoint IDs. Use their Windows names (never a
// user alias) to reject known pairs without blocking normal full-duplex cards.
inline bool isFeedback(const Settings& s, const Id& id, const std::vector<Device>& devices) {
    if (isFeedback(s,id)) return true;
    if (s.input != Input::Capture || s.source.empty()) return false;
    auto* source = findDevice(devices,s.source);
    auto* output = findDevice(devices,id);
    return source && output && cablePair(source->name,output->name);
}

inline bool assignable(const Settings& s, const Id& id) {
    return !id.empty() && !isFeedback(s, id) && routeById(s.routes, id) == s.routes.end();
}

inline bool soloActive(const Settings& s) {
    return std::any_of(s.routes.begin(), s.routes.end(), [](const Route& r) { return r.solo; });
}

inline float routeGain(const Settings& s, const Route& r, bool dim) {
    if (r.muted || (soloActive(s) && !r.solo)) return 0;
    return float(s.master * r.gain) * (dim ? .00001f : .0001f);
}

inline int queueMs(Profile p) {
    switch (p) {
        case Profile::Live: return 32;
        case Profile::Resilient: return 140;
        default: return 64;
    }
}

inline const wchar_t* profileName(Profile p) {
    switch (p) {
        case Profile::Live: return L"Live";
        case Profile::Resilient: return L"Stable";
        default: return L"Music";
    }
}

inline void normalize(Settings& s) {
    s.master = std::clamp(s.master, 0, 100);
    s.videoManual = std::clamp(s.videoManual, 0, maxVideoMs);
    s.videoTrim = std::clamp(s.videoTrim, -maxVideoMs, maxVideoMs);
    if (unsigned(s.input) > unsigned(Input::Tone)) s.input = Input::Capture;
    if (unsigned(s.profile) > unsigned(Profile::Resilient)) s.profile = Profile::Music;
    std::vector<Route> valid;
    for (auto r : s.routes) {
        if (r.id.empty() || routeById(valid, r.id) != valid.end() || isFeedback(s, r.id)) continue;
        r.gain = std::clamp(r.gain, 0, 100);
        r.delayMs = std::clamp(r.delayMs, 0, maxDelayMs);
        r.measuredMs = std::clamp(r.measuredMs, -1, maxVideoMs);
        valid.push_back(std::move(r));
        if (valid.size() == maxRoutes) break;
    }
    s.routes = std::move(valid);
    if (routeById(s.routes, s.reference) == s.routes.end())
        s.reference = s.routes.empty() ? L"" : s.routes.front().id;
    for (auto& [id, label] : s.labels) {
        if (unsigned(label.kind) > unsigned(Icon::Headphones)) label.kind = Icon::Auto;
        if (label.alias.size() > 80) label.alias.resize(80);
    }
}

inline int videoDelay(const Settings& s, int estimate) {
    return std::clamp(s.videoAuto ? estimate + s.videoTrim : s.videoManual, 0, maxVideoMs);
}

enum class Phase { Idle, Opening, Priming, Playing, Waiting, Missing, Failed, Blocked };

struct Metrics {
    Phase phase = Phase::Idle;
    float peak = 0;
    int queue = 0;      // End of capture to next audible frame, including endpoint padding.
    int deviceMs = 0;   // WASAPI's declared stream latency. Excludes remote speaker processing.
    int periodUs = 0;
    int rate = 0;
    int trimPpm = 0;
    int recoveries = 0;
    int gaps = 0;
    long error = 0;
};

struct Snapshot {
    std::vector<Device> devices;
    std::map<Id, Metrics> outputs;
    Metrics input;
    std::vector<wstring> activity;
    uint64_t activityRevision = 0;
    Id reference;
    int estimateMs = 0;
    bool measured = false;
    int beat = 0;
    int active = 0;
    int revision = 0;
    wstring message;
    bool measuring = false;
    bool checking = false;
    bool liveResults = false;
    float micPeak = 0;
    std::map<Id, int> measurements;
    std::map<Id, int> confidence;
    int measurementRevision = 0;
    std::map<Id, int> liveTrims;
    std::map<Id, int> liveArrivals;
};

inline int estimateVideo(const Settings& s, const Snapshot& snap, bool& measured) {
    int longest = 0;
    measured = false;
    for (const auto& r : s.routes) {
        if (routeGain(s, r, false) <= 0) continue;
        auto it = snap.outputs.find(r.id);
        if (it == snap.outputs.end() || it->second.phase != Phase::Playing) continue;
        const auto& m = it->second;
        int arrival = snap.liveArrivals.contains(r.id) ? snap.liveArrivals.at(r.id) : r.measuredMs;
        int value = m.queue + (arrival >= 0 ? arrival : m.deviceMs);
        if (value >= longest) {
            longest = value;
            measured = arrival >= 0;
        }
    }
    return longest ? std::clamp(longest, 0, maxVideoMs) : queueMs(s.profile);
}

inline std::map<Id, int> alignment(const std::map<Id, int>& arrivals) {
    int latest = 0;
    for (const auto& [id, ms] : arrivals) latest = std::max(latest, ms);
    std::map<Id, int> delays;
    for (const auto& [id, ms] : arrivals)
        if (ms >= 0) delays[id] = std::clamp(latest - ms, 0, maxDelayMs);
    return delays;
}

// Only a complete set of strong measurements can change live timing. Delay
// faster speakers. Never advance a speaker past the user's chosen minimum.
inline std::map<Id,int> liveAlignment(const Settings& s, const std::map<Id,int>& arrivals,
                                      const std::map<Id,int>& confidence) {
    std::map<Id,int> result;
    int latest = 0;
    for (const auto& r : s.routes) {
        if (routeGain(s,r,false) <= 0) continue;
        auto a = arrivals.find(r.id), c = confidence.find(r.id);
        if (a == arrivals.end() || a->second < 0 || c == confidence.end() || c->second < 35) return {};
        latest = std::max(latest, a->second + r.delayMs);
    }
    for (const auto& r : s.routes) {
        if (routeGain(s,r,false) <= 0) continue;
        int delay = latest - arrivals.at(r.id);
        if (delay > maxDelayMs) return {};
        result[r.id] = delay - r.delayMs;
    }
    return result;
}
} // namespace nouva
