// Explicit, bounded hardware check. Open only a selected VB-CABLE recording
// endpoint and the named playback devices. Never save, monitor a mic or play
// cues. The extra render streams are silent even while Nouva is playing.
#include "audio.hpp"
#include "wasapi.hpp"
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <thread>

using namespace nouva;

namespace {
enum class Stage { Baseline, Sustained, Bursts, Recovery };

struct Cpu {
    uint64_t idle{}, total{};
    static Cpu sample() {
        FILETIME idle{}, kernel{}, user{};
        if (!GetSystemTimes(&idle, &kernel, &user)) winrt::throw_last_error();
        auto ticks = [](FILETIME f) { return uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime; };
        return {ticks(idle), ticks(kernel) + ticks(user)};
    }
    double busySince(const Cpu& earlier) const {
        if (total <= earlier.total) return 0;
        return std::clamp(100. * (1. - double(idle - earlier.idle) / (total - earlier.total)), 0., 100.);
    }
};

// Keep at least one logical processor free. Load workers run below normal,
// share a deadline, and are joined on early exit as well as at stage end.
std::vector<std::jthread> load(Stage stage, Time start, Time end) {
    std::vector<std::jthread> pool;
    if (stage == Stage::Baseline || stage == Stage::Recovery) return pool;
    int cpus = int(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    int count = std::min({32, cpus - 1, stage == Stage::Bursts ? cpus * 3 / 4 : cpus / 2});
    if (count < 1) throw std::runtime_error("CPU load test requires two or more logical processors");
    for (int n = 0; n < count; ++n) {
        pool.emplace_back([=](std::stop_token stop) {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            volatile double result = 0;
            double value = .001 * (n + 1);
            while (!stop.stop_requested()) {
                Time now = clockNow();
                if (now >= end) return;
                if (stage == Stage::Bursts && (now - start) % sec >= 250 * ms) {
                    Sleep(5);
                    continue;
                }
                for (int i = 0; i < 8192; ++i) value = 3.87 * value * (1. - value);
                result = value;
            }
            (void)result;
        });
    }
    return pool;
}

struct Counters {
    int gaps{}, retries{};
    explicit Counters(const Snapshot& snap) : gaps(snap.input.gaps), retries(snap.input.recoveries) {
        for (const auto& [id, m] : snap.outputs) {
            gaps += m.gaps;
            retries += m.recoveries;
        }
    }
};

struct Reading {
    int low = INT_MAX, high = INT_MIN, correction = 0, count = 0;
    int64_t sum = 0;
    void add(int queue, int ppm) {
        low = std::min(low, queue);
        high = std::max(high, queue);
        correction = std::max(correction, std::abs(ppm));
        sum += queue;
        ++count;
    }
};

bool checkStage(const Audio& audio, const Settings& s, Stage stage, int seconds) {
    constexpr const char* labels[]{"baseline", "sustained", "bursts", "recovery"};
    auto snap = audio.snapshot();
    const auto initialInput = snap.input;
    const auto initialOutputs = snap.outputs;
    Counters before(snap);
    auto initial = Cpu::sample(), previous = initial;
    double peakCpu = 0;
    std::vector<Reading> readings(s.routes.size());
    std::vector<int> spread;
    int missing = 0;
    Time start = clockNow(), end = start + seconds * sec, nextCpu = start + 200 * ms;
    auto workers = load(stage, start, end);
    std::cout << "Stage " << labels[int(stage)] << ", " << seconds << " s, "
              << workers.size() << " load workers" << std::endl;
    while (clockNow() < end) {
        Sleep(45);
        snap = audio.snapshot();
        if (clockNow() >= nextCpu) {
            auto cpu = Cpu::sample();
            peakCpu = std::max(peakCpu, cpu.busySince(previous));
            previous = cpu;
            nextCpu = clockNow() + 200 * ms;
        }
        bool complete = snap.input.phase == Phase::Playing && snap.reference == s.reference;
        int earliest = INT_MAX, latest = INT_MIN;
        for (size_t i = 0; i < s.routes.size(); ++i) {
            const auto& r = s.routes[i];
            auto it = snap.outputs.find(r.id);
            if (it == snap.outputs.end() || it->second.phase != Phase::Playing) {
                complete = false;
                continue;
            }
            const auto& m = it->second;
            if (m.peak != 0) throw std::runtime_error("Unexpected signal on muted test route");
            int base = m.queue - r.delayMs;
            readings[i].add(base, m.trimPpm);
            earliest = std::min(earliest, base);
            latest = std::max(latest, base);
        }
        if (complete) spread.push_back(latest - earliest);
        else ++missing;
    }
    workers.clear();
    double averageCpu = Cpu::sample().busySince(initial);
    Counters after(snap);
    int gaps = after.gaps - before.gaps, retries = after.retries - before.retries;
    if (spread.empty()) throw std::runtime_error("No complete route readings");
    std::sort(spread.begin(), spread.end());
    auto percentile = [&](int p) { return spread[(spread.size() * p + 99) / 100 - 1]; };
    std::cout << std::fixed << std::setprecision(1)
              << "  System CPU mean/peak (200 ms) " << averageCpu << "/" << peakCpu
              << "%, " << spread.size() << " complete, " << missing << " unavailable, "
              << gaps << " gaps, " << retries << " retries\n"
              << "  Source gaps " << snap.input.gaps - initialInput.gaps
              << ", retries " << snap.input.recoveries - initialInput.recoveries << "\n"
              << "  Inter-output queue spread p50/p95/p99/max (ms) "
              << percentile(50) << "/" << percentile(95) << "/" << percentile(99) << "/" << spread.back() << "\n";
    for (size_t i = 0; i < readings.size(); ++i) {
        const auto& m = readings[i];
        const auto& id = s.routes[i].id;
        const auto& startRoute = initialOutputs.at(id);
        const auto& endRoute = snap.outputs.at(id);
        std::cout << "  Output " << i + 1 << " base queue min/mean/max (ms) "
                  << m.low << "/" << double(m.sum) / m.count << "/" << m.high
                  << ", peak absolute correction " << m.correction << " ppm, gaps "
                  << endRoute.gaps - startRoute.gaps << ", retries "
                  << endRoute.recoveries - startRoute.recoveries << "\n";
    }
    std::cout << std::flush;
    return !missing && !gaps && !retries && percentile(95) <= 4 && spread.back() <= 12;
}

Settings testSettings(const wchar_t* path) {
    auto loaded = loadSettings(path);
    auto& s = loaded.settings;
    if (loaded.fresh || !loaded.writable || s.input != Input::Capture || s.routes.size() < 2)
        throw std::runtime_error("Select a saved native VB-CABLE profile with at least two speakers");
    auto devices = audio::listDevices(audio::enumerator().get());
    auto* source = findDevice(devices, s.source);
    if (!source || !source->active || source->output || !source->name.starts_with(L"CABLE") ||
        source->name.find(L" Output (VB-Audio") == wstring::npos)
        throw std::runtime_error("Selected VB-CABLE source unavailable. No microphone or default fallback.");
    s.microphone.clear();
    s.master = 0;
    for (auto& r : s.routes) {
        auto* d = findDevice(devices, r.id);
        if (!d || !d->output || !d->active || isFeedback(s, r.id, devices))
            throw std::runtime_error("Selected playback endpoint unavailable or would cause feedback");
        r.muted = true;
        r.gain = 0;
    }
    return s;
}
}

int wmain(int argc, wchar_t** argv) try {
    if (argc != 3) return 2;
    int seconds = _wtoi(argv[2]);
    if (seconds < 10 || seconds > 120) return 2;
    winrt::init_apartment();
    auto settings = testSettings(argv[1]);
    Audio engine;
    engine.update(settings, true, false, false);
    auto deadline = clockNow() + 10 * sec;
    Snapshot snap;
    do {
        Sleep(100);
        snap = engine.snapshot();
        if (clockNow() >= deadline) throw std::runtime_error("Selected speakers did not all start");
    } while (snap.active != int(settings.routes.size()) || snap.input.phase != Phase::Playing);
    std::cout << "Muted hardware check, target " << queueMs(settings.profile)
              << " ms. Software queue measurements exclude saved delays and acoustic travel.\n";
    for (size_t i = 0; i < settings.routes.size(); ++i) {
        const auto& r = settings.routes[i];
        const auto& m = snap.outputs.at(r.id);
        std::cout << "  Output " << i + 1 << ": " << m.rate << " Hz, period "
                  << m.periodUs << " us, saved delay " << r.delayMs << " ms\n";
    }
    bool passed = true;
    for (auto stage : {Stage::Baseline, Stage::Sustained, Stage::Bursts, Stage::Recovery})
        if (!checkStage(engine, settings, stage, seconds)) passed = false;
    engine.update(settings, false, false, false);
    deadline = clockNow() + 5 * sec;
    while (engine.snapshot().active) {
        if (clockNow() >= deadline) throw std::runtime_error("Test streams did not stop");
        Sleep(50);
    }
    std::cout << (passed ? "PASS" : "FAIL") << " Speaker availability, gaps and software queue spread\n";
    return passed ? 0 : 1;
} catch (const winrt::hresult_error& e) {
    std::wcerr << e.message().c_str() << L"\n";
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
