#include "dsp.hpp"

namespace nouva {
// Precompute once before entering any audio thread. The 56 KiB Blackman
// windowed sinc table is shared read-only across every output and rate.
const std::array<float, Resampler::lobes * Resampler::phases + 2> Resampler::kernel = [] {
    std::array<float, lobes * phases + 2> data{};
    data[0] = 1;
    for (int i = 1; i < lobes * phases; ++i) {
        double x = std::numbers::pi * i / phases;
        double window = .42 + .5 * std::cos(x / lobes) + .08 * std::cos(2 * x / lobes);
        data[i] = float(window * std::sin(x) / x);
    }
    return data;
}();

float probe(double t, bool falling, int ceiling, bool quadrature) {
    constexpr double duration = sweepMs / 1000.;
    if (t < 0 || t >= duration) return 0;
    if (falling) t = duration - t;
    // 14 ms raised-cosine edges and a gentler top end. The falling probe
    // reverses both the phase and envelope of the rising one.
    double window = std::sin(std::numbers::pi * .5 * std::min({1., t / .014, (duration - t) / .014}));
    double phase = tau * t * (380. + .5 * (ceiling - 380.) * t / duration);
    return float(window * window * (1. - .28 * t / duration) *
                 (quadrature ? std::cos(phase) : std::sin(phase)));
}

Match matchProbe(std::span<const float> data, int hz, int maxSearchMs, bool falling, int ceiling) {
    if (hz < 8000 || hz > 384000 || maxSearchMs <= 0) return {};
    ceiling = std::min(ceiling, probeCeiling(hz));
    const int stride = std::max(1, hz / 16000);
    const int length = (hz * sweepMs / 1000 + stride - 1) / stride;
    const int limit = hz * std::min(maxSearchMs, 3000) / 1000 / stride;
    const int count = int(std::min<size_t>(data.size() / stride, limit + length));
    if (count < length || ceiling <= 380) return {};

    // Apply the same first difference to the signal and both phases of the
    // reference. This attenuates rumble and handles polarity or phase changes.
    std::vector<float> signal(count);
    std::vector<Stereo> kernel(length);
    double energy = 0;
    float previous = 0;
    Stereo last{};
    for (int i = 0; i < count; ++i) {
        float x = clean(data[size_t(i) * stride]);
        signal[i] = x - .92f * previous;
        previous = x;
        if (i < length) {
            double t = double(i * stride) / hz;
            Stereo v{probe(t, falling, ceiling), probe(t, falling, ceiling, true)};
            kernel[i] = v - last * .92f;
            energy += kernel[i].l * kernel[i].l;
            last = v;
        }
    }
    std::vector<double> scores(count - length + 1);
    int strongest = 0;
    double power = 0;
    for (int i = 0; i < length; ++i) power += signal[i] * signal[i];
    for (int i = 0; i <= count - length; ++i) {
        if (i) {
            float a = signal[i - 1], b = signal[i + length - 1];
            power += double(b * b) - double(a * a);
        }
        if (power < length * 1e-9) continue;
        double real = 0, imag = 0;
        for (int j = 0; j < length; ++j) {
            real += signal[i + j] * kernel[j].l;
            imag += signal[i + j] * kernel[j].r;
        }
        scores[i] = std::sqrt((real * real + imag * imag) / (energy * power));
        if (scores[i] > scores[strongest]) strongest = i;
    }

    // A nearby reflection can be louder than the direct path. Look for the
    // first substantial peak in the same group, rejecting a competing group
    // elsewhere. Search all significant peaks for the onset, but only count
    // the eight strongest, separated by at least 1 ms, towards confidence.
    const double best = scores[strongest];
    if (best < .17) return {};
    const int radius = hz * 24 / (1000 * stride);
    for (int i = 0; i < int(scores.size()); ++i)
        if (std::abs(i - strongest) > radius && scores[i] * 1.22 > best) return {};
    const int left = std::max(0, strongest - radius);
    const int right = std::min(int(scores.size()), strongest + radius + 1);
    const int separation = std::max(1, hz / (1000 * stride));
    int first = strongest;
    double strength = 0;
    for (int n = 0; ; ++n) {
        int peak = int(std::max_element(scores.begin() + left, scores.begin() + right) - scores.begin());
        if (scores[peak] < std::max(.10, best * .38)) break;
        first = std::min(first, peak);
        if (n < 8) strength += scores[peak] * scores[peak];
        std::fill(scores.begin() + std::max(left, peak - separation + 1),
                  scores.begin() + std::min(right, peak + separation), 0.);
    }
    return {int(std::lround(first * stride * 1000. / hz)),
            int(std::lround(100 * std::min(1., std::sqrt(strength))))};
}

Match pairedArrival(Match rising, Match falling) {
    if (rising.delayMs < 0 || falling.delayMs < 0 || std::abs(rising.delayMs - falling.delayMs) > 4) return {};
    return {(rising.delayMs + falling.delayMs + 1) / 2, std::min(rising.percent, falling.percent)};
}

static int historySlots(int fps, int delay) {
    // Allow for the displayed image, capture jitter and two arrivals per tick.
    return 3 + (fps * (delay + 35) + 999) / 1000;
}

static FrameBudget fitHistory(int width, int height, int slots, int fps, uint64_t bytes, double scale) {
    const auto pixels = bytes / 4 / slots;
    if (!pixels) return {};
    scale = std::min(scale, std::sqrt(double(pixels) / (double(width) * height)));
    // Even a one-pixel-wide strip needs at least one pixel on its short axis.
    int w = std::clamp(int(width * scale), 1, int(pixels));
    int h = std::clamp(int(height * scale), 1, int(pixels / w));
    return {w, h, slots, fps};
}

FrameBudget frameBudget(int width, int height, int delay) {
    // Keep the detached, resizable viewer's smaller working set.
    width = std::max(1, width);
    height = std::max(1, height);
    delay = std::clamp(delay, 0, maxVideoMs);
    const int fps = delay <= 350 ? 60 : delay <= 850 ? 40 : delay <= 1600 ? 30 : 24;
    return fitHistory(width,height,historySlots(fps,delay),fps,viewerHistoryBytes,
                      std::min({1., 2560. / width, 1440. / height}));
}

FrameBudget overlayBudget(int width, int height, int delay, uint64_t bytes) {
    width = std::max(1, width);
    height = std::max(1, height);
    delay = std::clamp(delay, 0, maxVideoMs);
    bytes = std::min(bytes, maxOverlayHistoryBytes);
    // Preserve individual pixels first. Never shorten the requested delay to
    // fit more frames, and avoid spending a second of 60 Hz history on long delays.
    const int target = delay <= 850 ? 60 : delay <= 1600 ? 30 : 24;
    for (int fps : {60, 48, 40, 30, 24}) {
        if (fps > target) continue;
        const int slots = historySlots(fps,delay);
        if (uint64_t(width) * height <= bytes / 4 / slots) return {width,height,slots,fps};
    }
    return fitHistory(width,height,historySlots(24,delay),24,bytes,1.);
}
}
