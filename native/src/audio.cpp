#include "audio.hpp"
#include <initguid.h>
#include "wasapi.hpp"
#include <mutex>
#include <thread>
#include <deque>

namespace nouva {
namespace {
using namespace audio;

struct Apartment {
    Apartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
    ~Apartment() { winrt::uninit_apartment(); }
};

struct Session {
    Timeline bus;
    std::atomic<int> target{64};
    std::atomic<int> sourcePeriodUs{10000};
    std::atomic<Time> tick{};
    std::atomic<double> referenceOffset{};
    std::atomic<bool> quiet{false};
};

// The manager owns one worker per selected, available device. All COM and
// buffering resources are private to that worker. No allocation, mutex or I/O
// to disk happens in the per-sample path.
class Endpoint {
    Session& session;
    Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle wake{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<Phase> state{Phase::Opening};
    std::atomic<long> error{};
    std::atomic<float> peak{};
    std::atomic<int> queued{}, latency{}, period{}, hz{}, ppm{}, recoveries{}, gaps{};
    std::atomic<double> offset{};
    std::atomic<Time> lastBlock{};
    std::thread worker;

    void describe(Stream& stream) {
        hz = stream.format.hz;
        period = stream.periodUs;
        latency = stream.latencyMs;
    }

    void capture() {
        Stream stream(id, input == Input::Loopback ? Flow::Loopback : Flow::Capture, fast, fast ? 0 : 200);
        describe(stream);
        auto& fmt = stream.format;
        std::vector<Stereo> block(stream.size);
        session.bus.begin(fmt.hz);
        stream.start();
        state = Phase::Waiting;
        error = 0;
        Time previous = 0;
        MultimediaThread priority;
        while (stream.wait(stop, input == Input::Loopback)) {
            stream.drain([&](const BYTE* bytes, UINT32 frames, Time stamp, bool discontinuity) {
                if (!frames || frames > block.size()) return;
                if (session.bus.resumePacket(previous, stamp, discontinuity, input == Input::Loopback)) ++gaps;
                float high = 0;
                for (UINT32 i = 0; i < frames; ++i) {
                    Stereo value = bytes ? fmt.read(bytes + size_t(i) * fmt.frameBytes) : Stereo{};
                    block[i] = value;
                    high = std::max({high, std::abs(value.l), std::abs(value.r)});
                }
                previous = stamp + Time(frames) * sec / fmt.hz;
                session.bus.append({block.data(), frames}, previous);
                peak = std::max(high, peak.load() * .90f);
                state = Phase::Playing;
                lastBlock = clockNow();
            });
        }
    }

    void testTone() {
        hz = sampleHz;
        period = 5000;
        session.bus.begin(sampleHz);
        std::array<Stereo, 480> block{};
        Time origin = clockNow();
        int64_t produced = 0;
        MultimediaThread priority;
        state = Phase::Playing;
        error = 0;
        while (WaitForSingleObject(stop, 3) == WAIT_TIMEOUT) {
            const auto now = clockNow();
            int64_t due = (now - origin) * sampleHz / sec;
            if (due - produced > sampleHz / 5) {
                origin = now;
                produced = 0;
                session.bus.begin(sampleHz);
                ++gaps;
                continue;
            }
            while (produced < due) {
                size_t count = size_t(std::min<int64_t>(block.size(), due - produced));
                for (size_t f = 0; f < count; ++f) {
                    float v = float(.12 * std::sin(tau * 440 * double(produced++ % sampleHz) / sampleHz));
                    block[f] = {v, v};
                }
                session.bus.append({block.data(), count}, origin + produced * sec / sampleHz);
            }
            lastBlock = now;
            peak = .12f;
        }
    }

    void render() {
        Stream stream(id, Flow::Render, fast, fast ? 0 : 120);
        describe(stream);
        auto rate = stream.format.hz;
        std::vector<Stereo> block(stream.size);
        Renderer reader;
        auto lead = [&](int target) {
            if (fast) return stream.size;
            int duration = renderLeadMs(target, session.sourcePeriodUs.load(), stream.periodUs);
            return std::min(stream.size, UINT32(int64_t(rate) * duration / 1000));
        };
        stream.submit(std::span(block).first(lead(session.target.load())), true);
        stream.start();
        state = Phase::Priming;
        error = 0;
        MultimediaThread priority;
        Time writtenThrough = 0;
        while (stream.wait(stop)) {
            UINT32 padding = stream.padding();
            int target = session.target.load();
            UINT32 desired = lead(target);
            if (padding >= desired) continue;
            auto chunk = std::span(block).first(desired - padding);
            Time now = clockNow();
            bool quiet = session.quiet.load();
            Mix mix{
                quiet ? 0.f : gain.load(), target, delay.load(), slot.load(),
                quiet ? 0 : session.tick.load(), reference ? 0. : session.referenceOffset.load(),
                quiet ? 0 : pingAt.load(),
                !padding && writtenThrough && now > writtenThrough + 4 * ms
            };
            auto result = reader.render(session.bus, chunk, rate, int(padding), now, mix);
            stream.submit(chunk, !result.ready && result.peak == 0);
            writtenThrough = now + Time(desired) * sec / rate;
            if (result.gap) ++gaps;
            queued = int(std::lround(result.queueMs));
            ppm = int(std::lround(result.ppm));
            offset = result.offsetMs;
            peak = std::max(result.peak, peak.load() * .90f);
            lastBlock = clockNow();
            state = result.ready ? Phase::Playing : Phase::Priming;
        }
    }

    void run() noexcept {
        try {
            Apartment apt;
            int attempts = 0;
            HANDLE events[]{stop, wake};
            while (WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
                state = Phase::Opening;
                auto opened = clockNow();
                try {
                    if (output) render();
                    else if (input == Input::Tone) testTone();
                    else capture();
                    break;
                } catch (...) {
                    error = winrt::to_hresult();
                    if (!output) session.bus.begin(0);
                    state = Phase::Failed;
                    peak = 0;
                    if (clockNow() - opened > 10 * sec) attempts = 0;
                    DWORD retry = DWORD(std::min(8000, 250 << std::min(attempts++, 5)));
                    if (WaitForMultipleObjects(2, events, FALSE, retry) == WAIT_OBJECT_0) break;
                    ++recoveries;
                }
            }
        } catch (...) {
            state = Phase::Failed;
            error = winrt::to_hresult();
        }
    }
public:
    const Id id;
    const bool output;
    const Input input;
    const bool fast;
    std::atomic<float> gain{};
    std::atomic<int> slot{}, delay{};
    std::atomic<Time> pingAt{};
    std::atomic<bool> reference{};

    Endpoint(Session& s, Id endpoint, bool out, Input in, bool low)
        : session(s), id(std::move(endpoint)), output(out), input(in), fast(low) {
        if (!stop || !wake) winrt::throw_last_error();
        worker = std::thread([this] { run(); });
    }

    ~Endpoint() {
        SetEvent(stop);
        if (worker.joinable()) worker.join();
        if (!output) session.bus.begin(0);
    }
    void retry() { if (state == Phase::Failed) SetEvent(wake); }
    double bias() const { return state == Phase::Playing ? offset.load() : 0; }
    Metrics metrics() const {
        Metrics m{state.load(), peak.load(), queued.load(), latency.load(), period.load(), hz.load(),
                  ppm.load(), recoveries.load(), gaps.load(), error.load()};
        if (clockNow() - lastBlock > 200 * ms) {
            m.peak = 0;
            if (!output && m.phase == Phase::Playing) m.phase = Phase::Waiting;
        }
        return m;
    }
};


// Measurements are opt-in. They use the same shared-mode speaker endpoint,
// a separate recording client, and two time-stamped chirps per audible route.
// The mic buffer never leaves memory. A cancellation never restarts transport.
struct Measurement {
    const int markerPercent;
    Handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::atomic<bool> done{false};
    std::atomic<float> micPeak{0};
    std::mutex guard;
    wstring message;
    std::map<Id, int> arrivals, quality;
    std::thread worker;

    void status(wstring text) {
        std::lock_guard lock(guard);
        message = std::move(text);
    }

    bool stopped() const { return WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0; }

    void route(const Settings& s, const Route& r, Stream& mic, float level) {
        Stream speaker(r.id, Flow::Render, s.profile == Profile::Live);
        int inRate = mic.format.hz, outRate = speaker.format.hz;
        const int ceiling = probeCeiling(std::min(inRate, outRate));
        const int intervalIn = inRate * probeSpacingMs / 1000;
        const int intervalOut = outRate * probeSpacingMs / 1000;
        const int samples = outRate * sweepMs / 1000;
        std::vector<float> up(samples), down(samples);
        for (int i = 0; i < samples; ++i) {
            up[i] = probe(double(i) / outRate, false, ceiling) * level;
            down[i] = probe(double(i) / outRate, true, ceiling) * level;
        }
        std::vector<Stereo> block(speaker.size);
        std::vector<float> capture(size_t(intervalIn) * 2);
        ProbeCursor inputCursor, outputCursor;
        speaker.submit(block, true);
        speaker.start();
        auto start = clockNow() + 420 * ms;
        static_assert(probeSearchMs + sweepMs + 60 <= probeSpacingMs);
        const Time stopAt = start + 2 * probeSpacingMs * ms;
        HANDLE events[]{cancel, mic.ready, speaker.ready};
        {
            MultimediaThread priority;
            while (clockNow() < stopAt) {
                auto which = WaitForMultipleObjects(3, events, FALSE, 100);
                if (which == WAIT_OBJECT_0) return;
                if (which == WAIT_OBJECT_0 + 1) {
                    mic.drain([&](const BYTE* raw, UINT32 count, Time stamp, bool discontinuity) {
                        int offset = inputCursor.take(stamp - start, int(count), inRate, discontinuity);
                        if (!raw) return;
                        float high = 0;
                        for (UINT32 i = 0; i < count; ++i, ++offset) {
                            auto v = mic.format.read(raw + size_t(i) * mic.format.frameBytes);
                            float sample = .5f * (v.l + v.r);
                            high = std::max(high, std::abs(sample));
                            if (offset >= 0 && size_t(offset) < capture.size()) capture[offset] = sample;
                        }
                        micPeak = std::max(high, micPeak.load() * .90f);
                    });
                } else if (which == WAIT_OBJECT_0 + 2) {
                    auto padding = speaker.padding();
                    auto output = std::span(block).first(speaker.size - padding);
                    Time stamp = clockNow() + Time(padding) * sec / outRate;
                    int offset = outputCursor.take(stamp - start, int(output.size()), outRate);
                    for (auto& frame : output) {
                        float value = 0;
                        if (offset >= 0 && offset < samples) value = up[offset];
                        else if (offset >= intervalOut && offset < intervalOut + samples)
                            value = down[offset - intervalOut];
                        frame = {value, value};
                        ++offset;
                    }
                    speaker.submit(output);
                } else if (which == WAIT_FAILED) winrt::throw_last_error();
            }
        }
        if (stopped()) return;
        auto first = matchProbe(std::span(capture).first(intervalIn), inRate, probeSearchMs, false, ceiling);
        if (stopped() || first.delayMs < 0) return;
        auto second = matchProbe(std::span(capture).subspan(intervalIn), inRate, probeSearchMs, true, ceiling);
        auto match = pairedArrival(first, second);
        if (match.delayMs >= 0) {
            arrivals[r.id] = match.delayMs;
            quality[r.id] = match.percent;
        }
    }

    Measurement(Settings s, bool dim, int levelPercent = 0) : markerPercent(levelPercent) {
        if (!cancel) winrt::throw_last_error();
        worker = std::thread([this, s = std::move(s), dim] {
            try {
                Apartment apt;
                status(L"Preparing room microphone...");
                if (WaitForSingleObject(cancel, 160) == WAIT_TIMEOUT) {
                    Stream mic(s.microphone, Flow::Capture);
                    mic.start();
                    int index = 0, eligible = 0;
                    for (const auto& r : s.routes) {
                        ++index;
                        if (stopped()) break;
                        float level = routeGain(s, r, dim);
                        if (level <= 0) continue;
                        ++eligible;
                        level *= (markerPercent ? markerPercent : 4) * .01f;
                        status((markerPercent ? L"Checking output " : L"Measuring output ") +
                               std::to_wstring(index) + L" of " + std::to_wstring(s.routes.size()) +
                               (markerPercent ? L" during playback." : L". Keep the room quiet."));
                        try { route(s, r, mic, level); }
                        catch (...) { if (stopped()) break; }
                    }
                    status(arrivals.empty() ? L"No reliable matches. Check mic, level and speaker." :
                           std::to_wstring(arrivals.size()) + L" of " + std::to_wstring(eligible) +
                           L" measured. Review before applying.");
                }
            } catch (...) {
                status(L"Microphone failed. Check Windows access and device.");
            }
            if (stopped()) { arrivals.clear(); quality.clear(); status(L"Measurement canceled."); }
            done = true;
        });
    }

    ~Measurement() {
        SetEvent(cancel);
        if (worker.joinable()) worker.join();
    }
};

struct Intent {
    Settings settings;
    SyncMode sync = SyncMode::Off;
    int markerPercent = 2;
    bool play = false, dim = false, tick = false;
    bool measure = false, cancel = false, resume = false, endTest = false;
    Id ping;
};
} // namespace

struct Audio::Impl {
    Session session;
    Handle shutdown{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle signal{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    Handle devicesChanged{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    mutable std::mutex guard;
    Intent desired;
    Snapshot view;
    std::unique_ptr<Endpoint> source;
    std::map<Id, std::unique_ptr<Endpoint>> outputs;
    std::unique_ptr<Measurement> measurement;
    std::map<Id, int> rejoins;
    std::map<Id, Phase> previous;
    Id audition;
    Time auditionEnds = 0;
    Time nextCheck = 0;
    std::thread coordinator;

    Impl() {
        if (!shutdown || !signal || !devicesChanged) winrt::throw_last_error();
        coordinator = std::thread([this] { run(); });
    }
    ~Impl() {
        SetEvent(shutdown);
        if (coordinator.joinable()) coordinator.join();
    }

    static void log(Snapshot& s, const wstring& text) {
        if (s.activity.size() >= 100) s.activity.erase(s.activity.begin());
        s.activity.push_back(timeText() + L"  " + text.substr(0,512));
        ++s.activityRevision;
    }

    Intent take() {
        std::lock_guard lock(guard);
        Intent copy = desired;
        desired.ping.clear();
        desired.measure = desired.cancel = desired.resume = desired.endTest = false;
        return copy;
    }

    void publish(const Snapshot& s) {
        std::lock_guard lock(guard);
        view = s;
    }

    void reconcile(Intent& intent, Snapshot& s, bool devicesUpdated) {
        auto& settings = intent.settings;
        bool fast = settings.profile == Profile::Live;
        auto available = [&](const Id& id, bool render) {
            auto* device = findDevice(s.devices, id);
            return device && device->active && device->output == render;
        };
        if (intent.resume) {
            outputs.clear();
            source.reset();
            log(s, L"Reopening devices after sleep.");
        }
        if (!intent.play && !intent.ping.empty() && !measurement && !intent.measure) {
            audition = intent.ping;
            auditionEnds = clockNow() + 750 * ms;
        }
        if (intent.play || intent.measure || intent.resume || intent.endTest || clockNow() >= auditionEnds)
            audition.clear();
        auto wanted = [&](const Id& id) { return intent.play || id == audition; };
        bool needSource = intent.play && (settings.input == Input::Tone ||
            available(settings.source, settings.input == Input::Loopback));
        if (source && (!needSource || source->id != settings.source || source->input != settings.input ||
                       source->fast != fast)) source.reset();
        if (needSource && !source) {
            source = std::make_unique<Endpoint>(session, settings.source, false, settings.input, fast);
            log(s, L"Opening audio source.");
        } else if (source && devicesUpdated) source->retry();

        for (auto it = outputs.begin(); it != outputs.end();) {
            const auto& id = it->first;
            if (!wanted(id) || !available(id, true) || isFeedback(settings, id, s.devices) ||
                routeById(settings.routes, id) == settings.routes.end() || it->second->fast != fast) {
                if (intent.play && routeById(settings.routes, id) != settings.routes.end()) ++rejoins[id];
                it = outputs.erase(it);
            } else ++it;
        }
        if (!intent.play) { rejoins.clear(); previous.clear(); }
        if (!intent.tick || !intent.play) session.tick = 0;
        else if (!session.tick) session.tick = clockNow();
        session.target = std::max(queueMs(settings.profile), session.target.load());
        int slot = 0;
        for (const auto& route : settings.routes) {
            int index = slot++;
            if (!wanted(route.id) || !available(route.id, true) || isFeedback(settings, route.id, s.devices)) continue;
            auto& output = outputs[route.id];
            if (!output) output = std::make_unique<Endpoint>(session, route.id, true, settings.input, fast);
            else if (devicesUpdated) output->retry();
            output->slot = index;
            output->gain = routeGain(settings, route, intent.dim);
            auto trim = s.liveTrims.find(route.id);
            output->delay = route.delayMs + (trim == s.liveTrims.end() ? 0 : trim->second);
            if (intent.ping == route.id && !measurement && !intent.measure)
                output->pingAt = clockNow();
        }
        if (intent.cancel && measurement) SetEvent(measurement->cancel);
        if (intent.cancel && !measurement && intent.measure) {
            s.measurements.clear();
            s.confidence.clear();
            s.message = L"Measurement canceled.";
            ++s.measurementRevision;
            intent.measure = false;
        }
        if (intent.measure && !measurement && !settings.microphone.empty() && intent.sync == SyncMode::Off) {
            s.measurements.clear();
            s.confidence.clear();
            s.liveResults = false;
            session.quiet = true;
            s.measuring = true;
            Settings selected = settings;
            std::erase_if(selected.routes,[&](const Route& r) {
                return !available(r.id,true) || isFeedback(settings,r.id,s.devices) ||
                       routeGain(settings,r,intent.dim) <= 0;
            });
            measurement = std::make_unique<Measurement>(std::move(selected), intent.dim);
            log(s, L"Started an in-memory room check.");
        }
    }

    void armMonitor(const Intent& old, Intent& next, Snapshot& s) {
        const auto& a = old.settings;
        const auto& b = next.settings;
        bool sameTiming = a.routes.size() == b.routes.size() &&
            std::equal(a.routes.begin(),a.routes.end(),b.routes.begin(),[](const Route& x, const Route& y) {
                return x.id == y.id && x.delayMs == y.delayMs && x.solo == y.solo && x.muted == y.muted &&
                       (x.gain == 0) == (y.gain == 0);
            });
        if (old.sync == next.sync && old.markerPercent == next.markerPercent && !next.resume &&
            a.profile == b.profile && a.microphone == b.microphone && sameTiming &&
            a.source == b.source && a.input == b.input && (a.master == 0) == (b.master == 0)) return;
        if (measurement && measurement->markerPercent) SetEvent(measurement->cancel);
        s.liveTrims.clear();
        s.liveArrivals.clear();
        if (s.liveResults || next.sync != SyncMode::Off) {
            s.measurements.clear();
            s.confidence.clear();
            s.liveResults = false;
            s.message = next.sync == SyncMode::Off ? L"" : L"Live sync is waiting for playback.";
        }
        nextCheck = clockNow() + 2 * sec;
    }

    void checkRoom(const Intent& intent, Snapshot& s) {
        if (intent.sync == SyncMode::Off || measurement || !intent.play || clockNow() < nextCheck) return;
        auto& settings = intent.settings;
        auto mic = findDevice(s.devices, settings.microphone);
        if (intent.dim || intent.tick || !mic || !mic->active || mic->output || !s.active) {
            s.message = !mic || !mic->active ? L"Live sync paused. Check the microphone." :
                        L"Live sync paused. Check playback, Dim and clicks.";
            return;
        }
        int audible = 0;
        for (const auto& r : settings.routes) {
            if (routeGain(settings,r,false) <= 0) continue;
            if (s.outputs.at(r.id).phase != Phase::Playing) {
                s.message = L"Live sync is waiting for a speaker.";
                return;
            }
            ++audible;
        }
        if (!audible) { s.message = L"Live sync is waiting for an audible speaker."; return; }
        s.checking = true;
        measurement = std::make_unique<Measurement>(settings,false,intent.markerPercent);
    }

    void collect(const Intent& intent, Snapshot& s) {
        const auto& settings = intent.settings;
        auto lastInput = s.input.phase;
        s.input = source ? source->metrics() : Metrics{intent.play ? Phase::Missing : Phase::Idle};
        session.sourcePeriodUs = s.input.periodUs > 0 ? s.input.periodUs : 10000;
        if (intent.play && s.input.phase != lastInput) {
            if (s.input.phase == Phase::Missing) log(s,L"Source offline. Selection retained.");
            if (s.input.phase == Phase::Failed) log(s,L"Source will retry. " + errorText(s.input.error));
            if (s.input.phase == Phase::Playing && lastInput != Phase::Waiting)
                log(s,L"Source running at " + std::to_wstring(s.input.rate) + L" Hz.");
        }
        s.outputs.clear();
        s.active = 0;
        int target = std::max(queueMs(settings.profile), (s.input.periodUs * 2 + 999) / 1000 + 6);
        Id first, preferred;
        for (const auto& r : settings.routes) {
            Metrics metrics;
            auto it = outputs.find(r.id);
            if (intent.play && it != outputs.end()) {
                metrics = it->second->metrics();
                metrics.recoveries += rejoins[r.id];
                target = std::max(target, (metrics.periodUs * 3 + 999) / 1000 + 4);
                if (metrics.phase == Phase::Playing) {
                    ++s.active;
                    if (first.empty()) first = r.id;
                    if (r.id == settings.reference) preferred = r.id;
                }
            } else if (isFeedback(settings,r.id,s.devices)) {
                metrics.phase = Phase::Blocked;
            } else if (auto* device = findDevice(s.devices, r.id); !device || !device->active) {
                metrics.phase = Phase::Missing;
            }
            if (intent.play && previous[r.id] != metrics.phase) {
                auto name = labelOf(settings, s.devices, r.id);
                switch (metrics.phase) {
                    case Phase::Playing: log(s, name + L" is playing."); break;
                    case Phase::Missing: log(s, name + L" disconnected. Route retained."); break;
                    case Phase::Blocked: log(s, name + L" would feed the input. Route blocked."); break;
                    case Phase::Failed: log(s, name + L" will retry. " + errorText(metrics.error)); break;
                    default: break;
                }
                previous[r.id] = metrics.phase;
            }
            s.outputs[r.id] = metrics;
        }
        s.reference = preferred.empty() ? first : preferred;
        session.target = std::clamp(target, 25, 500);
        double offset = 0;
        for (auto& [id, ep] : outputs) {
            ep->reference = id == s.reference;
            if (ep->reference) offset = ep->bias();
        }
        session.referenceOffset = offset;
        s.estimateMs = estimateVideo(settings, s, s.measured);
        Time tick = session.tick;
        s.beat = tick ? int(((clockNow() - tick) / sec) % 4) + 1 : 0;
        checkRoom(intent, s);
        if (measurement) {
            bool finished = measurement->done;
            bool live = measurement->markerPercent > 0;
            {
                std::lock_guard lock(measurement->guard);
                s.message = measurement->message;
            }
            s.micPeak = measurement->micPeak;
            if (finished) {
                if (live && (measurement->stopped() || intent.sync == SyncMode::Off)) {
                    s.message = intent.sync == SyncMode::Off ? L"" : L"Check interrupted. Retrying shortly.";
                    nextCheck = clockNow() + 5 * sec;
                } else {
                    s.measurements = measurement->arrivals;
                    s.confidence = measurement->quality;
                    s.liveResults = live;
                    if (live) {
                        nextCheck = clockNow() + 60 * sec;
                        auto proposed = liveAlignment(settings, s.measurements, s.confidence);
                        if (proposed.empty()) s.message = L"Uncertain reading. Timing unchanged.";
                        else if (intent.sync == SyncMode::Monitor) s.message = L"Monitor only. No delay changes.";
                        else {
                            s.liveArrivals = s.measurements;
                            for (const auto& r : settings.routes) {
                                if (!proposed.contains(r.id)) continue;
                                auto& trim = s.liveTrims[r.id];
                                if (std::abs(trim - proposed.at(r.id)) >= 2) trim = proposed.at(r.id);
                                auto it = outputs.find(r.id);
                                if (it != outputs.end()) it->second->delay = r.delayMs + trim;
                            }
                            s.message = L"Aligned for this session. Saved delays unchanged.";
                        }
                    }
                }
                ++s.measurementRevision;
                s.measuring = s.checking = false;
                s.micPeak = 0;
                measurement.reset();
                session.quiet = false;
                if (!s.message.empty()) log(s, s.message);
            }
        }
    }


    void serve(Snapshot& s) {
        auto e = enumerator();
        auto callbacks = winrt::make_self<Notifications>(devicesChanged.value);
        struct Registration {
            IMMDeviceEnumerator* owner;
            IMMNotificationClient* client;
            ~Registration() { if (client) owner->UnregisterEndpointNotificationCallback(client); }
        } registration{e.get(), SUCCEEDED(e->RegisterEndpointNotificationCallback(callbacks.get()))
                                  ? callbacks.get() : nullptr};
        HANDLE waits[]{shutdown, signal, devicesChanged};
        Intent intent;
        bool rescan = true, change = true;
        Time nextScan = 0, lastScan = 0;
        while (true) {
            Time now = clockNow();
            if (!audition.empty() && now >= auditionEnds) change = true;
            if (rescan || (nextScan && now >= nextScan) || now - lastScan > 15 * sec) {
                try {
                    s.devices = listDevices(e.get());
                    ++s.revision;
                    if (!lastScan) log(s, L"Windows audio devices ready.");
                } catch (...) {
                    log(s, L"Could not refresh devices. Retaining the previous list.");
                }
                lastScan = now;
                nextScan = 0;
                rescan = change = true;
            }
            if (change) {
                auto old = intent.play;
                auto next = take();
                armMonitor(intent,next,s);
                intent = std::move(next);
                if (old != intent.play) log(s, intent.play ? L"Playback requested." : L"Playback stopped.");
                reconcile(intent, s, rescan);
                rescan = change = false;
            }
            collect(intent, s);
            publish(s);
            auto result = WaitForMultipleObjects(3, waits, FALSE,
                (intent.play || measurement || !audition.empty()) ? 33 : (nextScan ? 150 : 1500));
            if (result == WAIT_OBJECT_0 || result == WAIT_FAILED) break;
            if (result == WAIT_OBJECT_0 + 1) change = true;
            if (result == WAIT_OBJECT_0 + 2 && !nextScan) nextScan = clockNow() + 120 * ms;
        }
    }

    void run() noexcept {
        Snapshot s;
        while (true) {
            HRESULT failure = S_OK;
            try {
                Apartment apartment;
                serve(s);
            } catch (...) {
                failure = winrt::to_hresult();
            }
            measurement.reset();
            outputs.clear();
            source.reset();
            if (SUCCEEDED(failure)) return;
            session.quiet = false;
            session.tick = 0;
            if (s.checking || s.measuring) ++s.measurementRevision;
            s.measuring = s.checking = false;
            s.message = L"Device service will retry. " + errorText(failure);
            s.input = Metrics{Phase::Failed};
            s.input.error = failure;
            s.active = 0;
            s.outputs.clear();
            log(s,s.message);
            publish(s);
            HANDLE waits[]{shutdown,signal,devicesChanged};
            auto reason = WaitForMultipleObjects(3,waits,FALSE,3000);
            if (reason == WAIT_OBJECT_0 || reason == WAIT_FAILED) return;
        }
    }
};

Audio::Audio() : impl(std::make_unique<Impl>()) {}
Audio::~Audio() = default;

void Audio::update(const Settings& s, bool play, bool dim, bool tick, SyncMode sync, int markerPercent) {
    std::lock_guard lock(impl->guard);
    const auto& old = impl->desired.settings;
    if (play != impl->desired.play || dim != impl->desired.dim || tick != impl->desired.tick || s.master != old.master ||
        s.routes != old.routes || s.microphone != old.microphone || s.profile != old.profile) {
        // The room-check worker owns a fixed gain snapshot. Stop it before
        // any further probe can use a level the listener has just changed.
        impl->desired.cancel = true;
    }
    impl->desired.settings = s;
    impl->desired.sync = !play || s.microphone.empty() ? SyncMode::Off : sync;
    impl->desired.markerPercent = std::clamp(markerPercent,1,5);
    impl->desired.play = play;
    impl->desired.dim = dim;
    impl->desired.tick = play && tick;
    SetEvent(impl->signal);
}

void Audio::refresh() { SetEvent(impl->devicesChanged); }
void Audio::resume() {
    std::lock_guard lock(impl->guard);
    impl->desired.resume = impl->desired.cancel = true;
    impl->desired.sync = SyncMode::Off;
    impl->desired.ping.clear();
    SetEvent(impl->signal);
    SetEvent(impl->devicesChanged);
}
void Audio::ping(const Id& id) {
    std::lock_guard lock(impl->guard);
    impl->desired.endTest = false;
    impl->desired.ping = id;
    SetEvent(impl->signal);
}
void Audio::testSpeaker(const Settings& draft, const Id& id, bool dim) {
    std::lock_guard lock(impl->guard);
    auto& intent = impl->desired;
    if (intent.play || intent.measure || intent.sync != SyncMode::Off) return;
    intent.settings = draft;
    intent.settings.master = std::min(draft.master,20);
    intent.dim = dim;
    intent.ping = id;
    intent.endTest = id.empty();
    SetEvent(impl->signal);
}
void Audio::measure() {
    std::lock_guard lock(impl->guard);
    impl->desired.measure = true;
    impl->desired.cancel = false;
    SetEvent(impl->signal);
}
void Audio::cancelMeasurement() {
    std::lock_guard lock(impl->guard);
    impl->desired.cancel = true;
    SetEvent(impl->signal);
}

Snapshot Audio::snapshot() const {
    std::lock_guard lock(impl->guard);
    return impl->view;
}
} // namespace nouva
