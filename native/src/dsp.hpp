#pragma once
#include "model.hpp"
#include <atomic>
#include <bit>
#include <memory>
#include <numbers>
#include <span>

namespace nouva {
using Time = int64_t; // QPC converted to 100 ns units, also used by WASAPI and Graphics Capture.
inline constexpr Time ms = 10000;
inline constexpr Time sec = 1000 * ms;
inline constexpr double tau = 2 * std::numbers::pi;

struct Stereo {
    float l = 0, r = 0;
    Stereo operator+(Stereo x) const { return {l + x.l, r + x.r}; }
    Stereo operator-(Stereo x) const { return {l - x.l, r - x.r}; }
    Stereo operator*(float v) const { return {l * v, r * v}; }
};

struct Head {
    uint64_t start = 0, end = 0;
    Time at = 0;
    int rate = 0;
    unsigned epoch = 0;
};

// One writer per timeline. Audio never waits for another sound card. An output
// owns its cursor and reads only the few frames required by its interpolator.
class Timeline {
    static constexpr size_t capacity = 1u << 20;
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    std::unique_ptr<std::atomic<uint64_t>[]> samples =
        std::make_unique<std::atomic<uint64_t>[]>(capacity);
    std::atomic<uint64_t> start{}, end{};
    std::atomic<Time> at{};
    std::atomic<int> rate{};
    std::atomic<unsigned> revision{}, epoch{};

    void publish(uint64_t cursor, Time endTime) {
        ++revision;
        at = endTime;
        end = cursor;
        ++revision;
    }

public:
    void begin(int sampleRate) {
        ++revision;
        start = end.load();
        at = 0;
        rate = sampleRate;
        ++epoch;
        ++revision;
    }

    void append(std::span<const Stereo> block, Time endTime) {
        auto cursor = end.load(std::memory_order_relaxed);
        for (const auto& s : block)
            samples[cursor++ & (capacity - 1)].store(std::bit_cast<uint64_t>(s), std::memory_order_relaxed);
        publish(cursor,endTime);
    }

    // Only fill a known, elapsed interval. Preserve all earlier samples that
    // are still queued for slower devices, even after a capture overrun.
    bool bridgeSilence(Time nextPacket) {
        auto previous = at.load();
        auto duration = nextPacket - previous;
        auto hz = rate.load();
        if (!previous || hz <= 0 || duration <= 0 || duration > 2550 * ms) return false;
        auto frames = uint64_t((duration * hz + sec/2) / sec);
        if (!frames || frames >= capacity) return false;
        auto cursor = end.load(std::memory_order_relaxed);
        for (uint64_t i = 0; i < frames; ++i)
            samples[cursor++ & (capacity - 1)].store(0,std::memory_order_relaxed);
        publish(cursor,nextPacket);
        return true;
    }

    // Return true for an actual input gap, even when its duration is known
    // and the rest of the timeline can be kept. Loopback has legitimate
    // packet-free pauses. A backward jump or a long outage starts a new epoch.
    bool resumePacket(Time previous, Time stamp, bool discontinuity, bool loopback) {
        const Time delta = stamp - previous;
        if (!previous || (!discontinuity && std::abs(delta) <= 35 * ms)) return false;
        if (std::abs(delta) <= 2 * ms) return true;
        if (delta > 0 && bridgeSilence(stamp)) return !(loopback && delta > 35 * ms);
        begin(rate.load());
        return true;
    }

    Head head() const {
        for (int i = 0; i < 8; ++i) {
            auto before = revision.load();
            if (before & 1) continue;
            Head h{start.load(), end.load(), at.load(), rate.load(), epoch.load()};
            if (before == revision.load()) {
                if (h.end - h.start > capacity) h.start = h.end - capacity;
                return h;
            }
        }
        return {}; // A preempted writer must never hold up a render callback.
    }

    Stereo get(uint64_t i) const {
        return std::bit_cast<Stereo>(samples[i & (capacity - 1)].load(std::memory_order_relaxed));
    }

};

// The same filter supports fractional drift and large rate changes. Widen
// the kernel before decimation so ultrasonics cannot fold back into music.
class Resampler {
    static constexpr int lobes = 28, phases = 512, unit = 1 << 14;
    static constexpr int width = lobes * phases * unit;
    static const std::array<float, lobes * phases + 2> kernel;
    const int increment, radius;
public:
    Resampler(int inputRate, int outputRate) :
        increment(inputRate > outputRate ? int(std::lround(.93 * phases * unit * outputRate / inputRate))
                                         : phases * unit),
        radius((width + increment - 1) / increment) {}

    Stereo sample(const Timeline& bus, const Head& head, double position) const {
        auto center = int64_t(position);
        if (increment == phases * unit && position == double(center)) return bus.get(center);
        auto first = std::max(int64_t(head.start), center - radius + 1);
        auto last = std::min(int64_t(head.end) - 1, center + radius);
        int offset = int(std::lround((double(first) - position) * increment));
        double weight = 0, l = 0, r = 0;
        for (auto i = first; i <= last; ++i, offset += increment) {
            int distance = std::abs(offset);
            if (distance >= width) continue;
            int k = distance / unit;
            float t = float(distance % unit) / unit;
            float w = kernel[k] + (kernel[k+1] - kernel[k]) * t;
            Stereo v = bus.get(i);
            l += w * v.l;
            r += w * v.r;
            weight += w;
        }
        if (weight <= 1e-6) return {};
        return {float(l / weight), float(r / weight)};
    }
};

inline float click(double seconds, int slot) {
    if (seconds < 0) return 0;
    int beat = int(seconds);
    double age = seconds - beat;
    if (age >= .035) return 0;
    double envelope = std::min(1., age / .0003) * std::exp(-age / .007) *
                      std::min(1., (.035 - age) / .003);
    return float(std::sin(tau * pitches[slot % voiceCount] * age) * envelope *
                 (beat % 4 == 0 ? .24 : .14));
}

inline float clean(float sample) {
    return std::isfinite(sample) ? std::clamp(sample, -1.f, 1.f) : 0.f;
}

struct Mix {
    float gain = 0;
    int baseMs = 64;
    int delayMs = 0;
    int slot = 0;
    Time tickAt = 0;
    double followMs = 0;
    Time ping = 0;
    bool missedDeadline = false;
};

// A larger WASAPI capacity should not add latency. Keep part of the existing
// target available for input delivery. The rest can absorb late render wakes.
inline int renderLeadMs(int target, int sourcePeriodUs, int outputPeriodUs) {
    int reserve = (2 * sourcePeriodUs + 999) / 1000 + 6;
    int floor = (2 * outputPeriodUs + 999) / 1000 + 2;
    return std::max(floor, std::min(114, target - reserve));
}

struct RenderResult {
    bool ready = false;
    bool gap = false;
    float peak = 0;
    double queueMs = 0;
    double ppm = 0;
    double offsetMs = 0;
};

class Renderer {
    bool primed = false;
    unsigned epoch = 0;
    int previousTarget = -1;
    Time lastPing = 0;
    Head lastHead;
    double cursor = 0, fadingCursor = 0;
    double lowError = 0;
    float gain = 0;
    int fade = 0, pingLeft = 0;

    static bool inside(double p, const Head& head) {
        return p >= double(head.start) && p < double(head.end);
    }

public:
    void reset() { primed = false; gain = 0; lowError = 0; fade = 0; }

    RenderResult render(const Timeline& bus, std::span<Stereo> out, int hz, int padding,
                        Time now, const Mix& mix) {
        RenderResult result;
        if (out.empty() || hz <= 0) return result;
        auto h = bus.head();
        if (!h.epoch) h = lastHead; // Writer preempted while publishing a packet.
        else lastHead = h;
        if (h.epoch != epoch) { reset(); epoch = h.epoch; }
        const int ramp = std::max(1, hz / 160);
        const int target = mix.baseMs + mix.delayMs;
        const float slope = 1.f / ramp;
        if (mix.ping && mix.ping != lastPing) {
            lastPing = mix.ping;
            // Never replay a pending audition on a device that reopened much later.
            if (now - mix.ping < 500 * ms && mix.gain > 0) pingLeft = hz / 5;
        }
        if (mix.gain <= 0) pingLeft = 0;
        const double clickBase = mix.tickAt ? double(now - mix.tickAt - target * ms) / sec +
                                               double(padding) / hz : 0;
        // Cues are scheduled against presentation time. They also work when
        // Windows loopback has no audio packets or a source is disconnected.
        auto emit = [&](Stereo& dst, Stereo value, size_t index) {
            if (mix.tickAt) {
                float tick = click(clickBase + double(index) / hz, mix.slot);
                value = value + Stereo{tick, tick};
            }
            if (pingLeft > 0) {
                double t = double(hz / 5 - pingLeft) / hz;
                float tone = float(.23 * std::sin(tau * 880 * t) * std::sin(5 * std::numbers::pi * t));
                value = value * .65f + Stereo{tone, tone};
                --pingLeft;
            }
            gain += std::clamp(mix.gain - gain, -slope, slope);
            dst = {clean(value.l * gain), clean(value.r * gain)};
            result.peak = std::max({result.peak, std::abs(dst.l), std::abs(dst.r)});
        };
        auto idle = [&] {
            result.gap = primed;
            if (primed) reset();
            if (mix.tickAt || pingLeft) {
                gain = mix.gain; // Both cues have their own attack from silence.
                for (size_t i = 0; i < out.size(); ++i) emit(out[i], {}, i);
            } else {
                gain = 0;
                std::fill(out.begin(), out.end(), Stereo{});
            }
            return result;
        };
        if (!h.rate || !h.at || h.end <= h.start || now - h.at > (target + 100) * ms) return idle();
        double framesPerMs = h.rate / 1000.;
        double step = double(h.rate) / hz;
        double elapsed = std::max(double(now - h.at) / ms, -5.);
        double headNow = double(h.end) + elapsed * framesPerMs;
        double desired = headNow - (target + mix.followMs) * framesPerMs + padding * step;
        double error = (desired - cursor) / framesPerMs;
        bool jump = !primed || previousTarget != target || mix.missedDeadline || std::abs(error) > 24;
        if (jump) {
            if (mix.missedDeadline) { gain = 0; fade = 0; }
            else if (primed && inside(cursor, h)) { fadingCursor = cursor; fade = ramp; }
            if (primed && previousTarget == target) result.gap = true;
            cursor = desired;
            lowError = 0;
            previousTarget = target;
        } else {
            // Low-pass packet timing jitter. A positive error means we are
            // behind the source clock and must consume slightly faster.
            double alpha = 1 - std::exp(-double(out.size()) / (hz * .35));
            lowError += (error - lowError) * alpha;
        }
        result.ppm = std::clamp(lowError * 420., -2500., 2500.);
        result.queueMs = (headNow - cursor + padding * step) / framesPerMs;
        // A slow reference has a positive error (extra queue). The followers
        // must add that queue to their target as well, preserving manual offsets.
        result.offsetMs = std::clamp(lowError, -4., 4.);
        step *= 1. + result.ppm * .000001;
        if (!inside(cursor, h)) return idle();
        primed = true;
        const Resampler filter(h.rate, hz);
        bool full = inside(cursor + step * (out.size() - 1), h);
        for (size_t i = 0; i < out.size(); ++i) {
            Stereo value{};
            if (full || inside(cursor, h)) value = filter.sample(bus, h, cursor);
            if (fade > 0) {
                if (inside(fadingCursor, h)) {
                    auto old = filter.sample(bus, h, fadingCursor);
                    value = value + (old - value) * (float(fade) / ramp);
                }
                fadingCursor += step;
                --fade;
            }
            emit(out[i], value, i);
            cursor += step;
        }
        if (!full) {
            result.gap = true;
            reset();
        }
        result.ready = true;
        return result;
    }
};

// Two different sweeps must identify the same arrival. Prepare their samples
// before the real-time loop. Limit the top frequency on narrow-band devices.
inline constexpr int sweepMs = 140, probeSpacingMs = 1300, probeSearchMs = 1100;
inline int probeCeiling(int hz) { return std::min(5900, hz * 42 / 100); }
float probe(double seconds, bool falling = false, int ceiling = 5900, bool quadrature = false);

// Packet timestamps wobble by a fraction of a millisecond even on a healthy
// endpoint. Recomputing the oscillator phase on each wake tears the sweep.
// Keep adjacent samples contiguous unless the endpoint actually lost time.
class ProbeCursor {
    int next = 0;
    bool valid = false;
public:
    int take(Time relative, int frames, int rate, bool discontinuity = false) {
        int stamp = int(std::llround(double(relative) * rate / sec));
        if (!valid || discontinuity || std::abs(stamp - next) > rate / 250) next = stamp;
        valid = true;
        int start = next;
        next += frames;
        return start;
    }
};

struct Match { int delayMs = -1, percent = 0; };
Match matchProbe(std::span<const float> data, int hz, int maxSearchMs = probeSearchMs,
                 bool falling = false, int ceiling = 5900);
Match pairedArrival(Match rising, Match falling);

struct FrameBudget { int width, height, slots, fps; };
inline constexpr uint64_t viewerHistoryBytes = 128ull << 20;
inline constexpr uint64_t minOverlayHistoryBytes = 32ull << 20;
inline constexpr uint64_t maxOverlayHistoryBytes = 1280ull << 20;
inline int pictureHistoryMs(int delay) {
    // Leave room for small changes in the automatic estimate without rebuffering.
    return std::min(maxVideoMs, ((std::clamp(delay,0,maxVideoMs) + 99) / 100) * 100 + 30);
}
FrameBudget frameBudget(int width, int height, int delay);
FrameBudget overlayBudget(int width, int height, int delay, uint64_t bytes);

template<class Queue>
size_t lastDue(const Queue& frames, Time deadline) {
    size_t count = 0;
    for (const auto& frame : frames) {
        if (frame.at > deadline) break;
        ++count;
    }
    return count;
}
} // namespace nouva
