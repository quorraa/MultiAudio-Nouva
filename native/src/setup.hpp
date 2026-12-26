#pragma once
#include "model.hpp"

namespace nouva::ui {
enum class SourceMode { Cable, Loopback, Recording, Test };
enum class GuideStep { Source, Speakers, Review };

inline bool cableOutput(const wstring& name) {
    return name.starts_with(L"CABLE") && name.find(L" Output (VB-Audio") != wstring::npos;
}

inline wstring playerEnd(const wstring& name) {
    auto marker = name.find(L" Output (VB-Audio");
    return cableOutput(name) ? name.substr(0,marker) + L" Input" : L"CABLE Input";
}

// Only the committed Settings are serialized. A guide can sit open during
// device changes without starting capture or overwriting the existing mix.
struct Setup {
    bool active = false, automatic = false;
    GuideStep step = GuideStep::Source;
    SourceMode mode = SourceMode::Cable;
    Settings draft;
    std::array<Id,3> remembered;
    std::vector<Id> outputIds; // Stable control keys across a hot plug or a rescan.

    static bool matches(const Device& device, SourceMode choice) {
        if (!device.active) return false;
        switch (choice) {
            case SourceMode::Cable: return !device.output && cableOutput(device.name);
            case SourceMode::Loopback: return device.output;
            case SourceMode::Recording: return !device.output;
            default: return false;
        }
    }

    bool sourceReady(const std::vector<Device>& devices) const {
        if (mode == SourceMode::Test) return true;
        auto d = findDevice(devices,draft.source);
        return d && matches(*d,mode);
    }
    bool selected(const Id& id) const { return routeById(draft.routes,id) != draft.routes.end(); }
    bool eligible(const Id& id, const std::vector<Device>& devices) const {
        auto d = findDevice(devices,id);
        return d && d->active && d->output && !isFeedback(draft,id,devices);
    }
    size_t online(const std::vector<Device>& devices) const {
        return std::count_if(draft.routes.begin(),draft.routes.end(),
            [&](const Route& r) { return eligible(r.id,devices); });
    }
    bool conflict(const std::vector<Device>& devices) const {
        return std::any_of(draft.routes.begin(),draft.routes.end(),
            [&](const Route& r) { return isFeedback(draft,r.id,devices); });
    }
    bool ready(const std::vector<Device>& devices) const {
        return sourceReady(devices) && !conflict(devices) && online(devices) > 0;
    }
    wstring sourceLabel(const std::vector<Device>& devices) const {
        if (mode == SourceMode::Test) return L"440 Hz test tone";
        if (auto d = findDevice(devices,draft.source)) return d->name;
        return draft.source.empty() ? L"Choose a device" : labelOf(draft,devices,draft.source);
    }
    wstring instructions(const std::vector<Device>& devices) const {
        if (step == GuideStep::Source) {
            switch (mode) {
                case SourceMode::Cable:
                    if (!sourceReady(devices)) return L"Connect VB-CABLE, choose Loopback or try Test tone.";
                    return L"Set your player's output to " + playerEnd(sourceLabel(devices)) +
                           L". Nouva receives " + sourceLabel(devices) + L".";
                case SourceMode::Loopback: return L"Choose the device already playing music. It will keep playing.";
                case SourceMode::Recording: return L"Choose an input. Use headphones with a microphone to avoid feedback.";
                case SourceMode::Test: return L"After setup, Play starts a continuous 440 Hz tone. Press Stop to end it.";
            }
        }
        if (!sourceReady(devices)) return L"Source unavailable. Go back and choose a connected source.";
        if (conflict(devices)) return L"Remove the selected output that matches your source.";
        if (step == GuideStep::Speakers) return L"Select at least one connected speaker. Lower volume before testing.";
        if (!online(devices)) return L"Go back to select a connected speaker.";
        auto details = sourceLabel(devices) + L". Master " + std::to_wstring(draft.master) + L" percent. Outputs. ";
        for (const auto& r : draft.routes)
            details += labelOf(draft,devices,r.id) + (!eligible(r.id,devices) ? L", offline. " :
                      !canTest(r.id,devices) ? L", silent. " : L". ");
        return details + L"Save, then press Play in Mix.";
    }
    void select(SourceMode choice, const std::vector<Device>& devices, const Id& explicitId = {}) {
        mode = choice;
        draft.input = choice == SourceMode::Loopback ? Input::Loopback :
                      choice == SourceMode::Test ? Input::Tone : Input::Capture;
        draft.source.clear();
        if (choice == SourceMode::Test) return;
        auto& id = remembered[size_t(choice)];
        if (!explicitId.empty()) {
            auto d = findDevice(devices,explicitId);
            if (d && matches(*d,choice)) id = d->id;
        }
        // Recording devices, including microphones, always require an explicit choice.
        if (id.empty() && choice != SourceMode::Recording) {
            for (const auto& d : devices) {
                if (!matches(d,choice)) continue;
                if (id.empty()) id = d.id;
                if (choice == SourceMode::Cable ? d.name.starts_with(L"CABLE Output (") : d.preferred) {
                    id = d.id;
                    break;
                }
            }
        }
        draft.source = id;
        if (auto d = findDevice(devices,id)) draft.labels[id].lastName = d->name;
    }
    void refresh(const std::vector<Device>& devices) {
        auto remember = [&](const Id& id) {
            if (std::find(outputIds.begin(),outputIds.end(),id) == outputIds.end())
                outputIds.push_back(id);
        };
        for (const auto& d : devices) if (d.output && d.active) remember(d.id);
        for (const auto& r : draft.routes) remember(r.id);
        if (automatic && !devices.empty()) {
            bool cable = false;
            int playback = 0;
            for (const auto& d : devices) {
                cable |= matches(d,SourceMode::Cable);
                if (matches(d,SourceMode::Loopback)) ++playback;
            }
            automatic = false;
            select(!cable && playback > 1 ? SourceMode::Loopback : SourceMode::Cable,devices);
        } else if (draft.source.empty() && mode != SourceMode::Test) {
            select(mode,devices);
        }
    }
    void begin(const Settings& s, const std::vector<Device>& devices) {
        *this = Setup{};
        active = true;
        draft = s;
        if (s.input == Input::Tone) mode = SourceMode::Test;
        else if (!s.source.empty()) {
            auto d = findDevice(devices,s.source);
            auto it = s.labels.find(s.source);
            bool cable = d ? cableOutput(d->name) : it != s.labels.end() && cableOutput(it->second.lastName);
            mode = s.input == Input::Loopback ? SourceMode::Loopback : cable ? SourceMode::Cable : SourceMode::Recording;
            remembered[size_t(mode)] = s.source;
        } else {
            automatic = true;
            if (s.routes.empty()) draft.master = 20;
        }
        refresh(devices);
    }
    bool toggle(const Id& id, const std::vector<Device>& devices, const Settings& original) {
        auto it = routeById(draft.routes,id);
        if (it != draft.routes.end()) {
            draft.routes.erase(it);
            return true;
        }
        if (!eligible(id,devices) || draft.routes.size() >= maxRoutes) return false;
        auto old = routeById(original.routes,id);
        draft.routes.push_back(old == original.routes.end() ? Route{id} : *old);
        draft.labels[id].lastName = findDevice(devices,id)->name;
        return true;
    }
    bool canTest(const Id& id, const std::vector<Device>& devices) const {
        auto it = routeById(draft.routes,id);
        return it != draft.routes.end() && eligible(id,devices) && routeGain(draft,*it,false) > 0;
    }
    Settings result(const std::vector<Device>& devices) const {
        auto s = draft;
        for (const auto& d : devices)
            if (selected(d.id) || d.id == s.source || d.id == s.microphone) s.labels[d.id].lastName = d.name;
        s.setupPending = false;
        normalize(s);
        return s;
    }
};
}
