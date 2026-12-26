#include "wasapi.hpp"
#include "audio.hpp"
#include "setup.hpp"
#include "viewer_input.hpp"
#include <audiopolicy.h>
#include <winrt/base.h>
#include <cstdio>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace nouva;
#define CHECK(condition) do { if (!(condition)) throw std::runtime_error( \
    "Line " + std::to_string(__LINE__) + " failed: " #condition); } while (0)

static void testPictureMapping() {
    POINT p{};
    CHECK(!PictureArea{}.map(p));
    // A downscaled 4K capture letterboxed in a square viewer.
    auto wide = PictureArea::fit(960,960,1280,720,3840,2160);
    p = {0,209}; CHECK(!wide.map(p));
    p = {0,210}; CHECK(wide.map(p) && p.x == 2 && p.y == 2);
    p = {959,749}; CHECK(wide.map(p) && p.x == 3838 && p.y == 2158);
    p = {500,750}; CHECK(!wide.map(p));
    p = {960,520}; CHECK(!wide.map(p));
    p = {-1,180}; CHECK(wide.map(p,true) && p.x < 0 && p.y < 0);
    // The fractional texture scale is the one used in the draw call.
    auto tall = PictureArea::fit(1001,800,500,1000,1000,2000);
    p = {299,100}; CHECK(!tall.map(p));
    p = {300,100}; CHECK(tall.map(p) && p.x == 0);
    p = {500,400}; CHECK(tall.map(p) && p.x == 500 && p.y == 1001);
    p = {700,400}; CHECK(!tall.map(p));
    p = {199,99};
    CHECK(PictureArea::fit(200,100,10,5,100,50).map(p) && p.x == 99 && p.y == 49);
    std::cout << "PASS Viewer pointer mapping, downscaled capture, bars, edges and outside drag\n";
}

static void testFormats() {
    CHECK(clean(2.5f) == 1 && clean(-4.f) == -1);
    CHECK(clean(std::numeric_limits<float>::quiet_NaN()) == 0);
    CHECK(clean(std::numeric_limits<float>::infinity()) == 0);
    for (int channels : {1, 2, 6}) for (int bits : {8, 16, 24, 32, 0}) {
        WAVEFORMATEX f{};
        f.wFormatTag = bits == 0 ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
        f.nChannels = WORD(channels);
        f.nSamplesPerSec = 48000;
        f.wBitsPerSample = WORD(bits == 0 ? 32 : bits);
        f.nBlockAlign = WORD(f.nChannels * f.wBitsPerSample / 8);
        audio::Format fmt(f);
        std::array<BYTE, 128> bytes{};
        bytes.fill(0xcd);
        Stereo sample{-.53f, .25f};
        fmt.write(bytes.data(), {&sample, 1});
        auto restored = fmt.read(bytes.data());
        auto tolerance = bits == 8 ? .008 : .00004;
        CHECK(std::abs(restored.l - (channels == 1 ? -.14f : -.53f)) < tolerance);
        CHECK(std::abs(restored.r - (channels == 1 ? -.14f : .25f)) < tolerance);
        for (int i=2; i<channels; ++i) CHECK(fmt.readSample(bytes.data() + i*fmt.bytes) == 0);
        CHECK(bytes[fmt.frameBytes] == 0xcd);
    }
    std::cout << "PASS Windows PCM and float sample formats for mono, stereo and surround endpoints\n";
}

static void testPlayback() {
    Timeline bus;
    for (int preload : {32, 64, 140, 220, 240, 260}) {
        bus.begin(48000);
        std::vector<Stereo> block(size_t(48 * preload), {.25f, -.25f});
        const Time t0 = 3 * sec;
        bus.append(block, t0);
        Renderer reader;
        Mix mix{1, std::min(100, preload - 2)};
        std::array<Stereo, 480> output{};
        for (int i = 0; i < 100; ++i) {
            auto time = t0 + i * 10 * ms;
            if (i > 0) bus.append(std::span(block).first(480), time);
            auto result = reader.render(bus, output, 48000, 0, time, mix);
            CHECK(result.ready && !result.gap);
            CHECK(std::abs(result.queueMs - mix.baseMs) < .1);
            for (const auto frame : output) {
                CHECK(frame.l > 0 && frame.r < 0);
                if (i) CHECK(frame.l == .25f && frame.r == -.25f);
            }
        }
        mix.gain = 0;
        auto now = t0 + sec;
        bus.append(std::span(block).first(480), now);
        reader.render(bus, output, 48000, 0, now, mix);
        CHECK(output.front().l > .2f && output.back().l == 0);
        CHECK(reader.render(bus, output, 48000, 0, now + sec, mix).gap);
        CHECK(output[10].l == 0);
        bus.begin(44100);
        CHECK(!reader.render(bus, output, 48000, 0, now + sec, mix).ready);
    }
    std::cout << "PASS Startup, low queue, former read-ahead gap, mute ramp, starvation and restart\n";
}

static void testSilence() {
    Timeline bus;
    bus.begin(48000);
    Renderer reader;
    Mix mix{1, 64};
    std::array<Stereo, 480> out{};
    auto now = 4 * sec;
    mix.ping = now;
    float peak = 0;
    for (int i = 0; i < 25; ++i) {
        auto frame = reader.render(bus, out, 48000, 0, now, mix);
        CHECK(!frame.ready && !frame.gap);
        peak = std::max(peak, frame.peak);
        if (i >= 20) CHECK(frame.peak == 0);
        now += 10 * ms;
    }
    CHECK(peak > .20f);
    Renderer reconnected;
    CHECK(reconnected.render(bus, out, 48000, 0, now + sec, mix).peak == 0);
    mix.tickAt = now - 64 * ms;
    CHECK(reader.render(bus, out, 48000, 0, now, mix).peak > .10f);
    mix.tickAt = 0;
    mix.delayMs = 350;
    std::vector<Stereo> source(48000, {.4f, .4f});
    bus.append(source, now);
    for (int i = 0; i < 42; ++i) {
        const auto frame = reader.render(bus, out, 48000, 0, now + i * 10 * ms, mix);
        CHECK(frame.ready);
        if (i > 0) CHECK(std::abs(out[0].l - .4f) < .0001f);
        if (i == 41) CHECK(frame.gap && out.back().l == 0);
    }
    CHECK(reader.render(bus, out, 48000, 0, now + 420 * ms, mix).peak == 0);
    auto epoch = bus.head().epoch;
    CHECK(!bus.resumePacket(now, now + 500*ms, true, true));
    CHECK(bus.head().epoch == epoch && bus.head().end == 72000);
    CHECK(bus.get(47999).l == .4f && bus.get(48000).l == 0);
    CHECK(!bus.bridgeSilence(now) && !bus.bridgeSilence(now + 4*sec));
    bus.append(std::span(source).first(480),now+510*ms);
    Renderer slow;
    mix.delayMs = 500;
    CHECK(slow.render(bus,out,48000,0,now+510*ms,mix).peak == .4f);
    CHECK(slow.render(bus,out,48000,0,now+620*ms,mix).ready && out.back().l == 0);
    CHECK(slow.render(bus,out,48000,0,now+1064*ms,mix).peak == .4f);
    std::cout << "PASS Cues during loopback silence, stale audition suppression and delayed audio tail\n";
}

static void testStalls() {
    CHECK(renderLeadMs(64, 10000, 10000) == 38);
    CHECK(renderLeadMs(140, 10000, 10000) == 114);
    CHECK(renderLeadMs(64, 20000, 10000) == 22);
    CHECK(renderLeadMs(94, 10000, 30000) >= 60);
    Timeline bus;
    bus.begin(48000);
    std::vector<Stereo> input(48000, {.35f, .35f});
    bus.append(input, sec);
    const auto epoch = bus.head().epoch;
    CHECK(!bus.resumePacket(sec, sec + ms, false, false));
    CHECK(bus.resumePacket(sec, sec - ms, true, false));
    CHECK(bus.resumePacket(sec, sec + 75*ms, true, false));
    CHECK(bus.head().epoch == epoch && bus.head().end == 48000 + 75*48);
    CHECK(bus.get(47999).l == .35f && bus.get(48000).l == 0 && bus.get(51599).l == 0);
    bus.append(std::span(input).first(480), sec + 85*ms);
    CHECK(bus.get(51600).l == .35f);
    std::array<Stereo, 480> block{};
    Renderer delayed;
    Mix mix{1,64,248};
    auto previous = delayed.render(bus, block, 48000, 0, sec + 85*ms, mix);
    CHECK(previous.ready && !previous.gap && previous.peak > .34f);
    // A late wake while the Windows queue still covers the delay changes
    // padding and time by opposite amounts. It must not cause a timing jump.
    Renderer reader;
    CHECK(reader.render(bus, block, 48000, 28*48, sec + 85*ms, mix).ready);
    auto covered = reader.render(bus, block, 48000, 8*48, sec + 115*ms, mix);
    CHECK(covered.ready && !covered.gap && std::abs(covered.queueMs - 312) < .01);
    // A real underrun smaller than the generic 24 ms jump threshold must
    // return directly to the correct timestamp rather than drift for seconds.
    mix.missedDeadline = true;
    auto late = reader.render(bus, block, 48000, 0, sec + 145*ms, mix);
    CHECK(late.ready && late.gap && std::abs(late.queueMs - 312) < .01);
    CHECK(block.front().l < .01f && block.back().l > .34f);
    mix.missedDeadline = false;
    auto recovered = reader.render(bus, block, 48000, 0, sec + 155*ms, mix);
    CHECK(recovered.ready && !recovered.gap && std::abs(recovered.queueMs - 312) < .01);
    CHECK(bus.resumePacket(sec + 85*ms, sec - 20*ms, true, false));
    CHECK(bus.head().epoch != epoch && bus.head().start == bus.head().end);
    // Verify all three cursors after the same scheduling stall. Windows
    // continues to consume the padding until the queue actually runs dry.
    for (int base : {64, 140}) for (int wakeMs : {10, 25, 36, 46, 75, 105, 130, 180}) {
        int lead = renderLeadMs(base, 10000, 10000);
        std::array<Renderer, 3> readers;
        std::array<int, 3> delays{248, 116, 0};
        std::vector<Stereo> renderBlock(lead * 48);
        bus.begin(48000);
        bus.append(input, sec);
        for (int i = 0; i < 3; ++i) {
            Mix route{1, base, delays[i]};
            auto first = readers[i].render(bus, renderBlock, 48000, 0, sec, route);
            CHECK(first.ready && !first.gap);
        }
        auto wake = sec + wakeMs * ms;
        bus.append(std::span(input).first(wakeMs * 48), wake);
        int padding = std::max(0, lead - wakeMs) * 48;
        for (int i = 0; i < 3; ++i) {
            Mix route{1, base, delays[i]};
            route.missedDeadline = wakeMs > lead + 4;
            auto chunk = std::span(renderBlock).first(renderBlock.size() - padding);
            auto result = readers[i].render(bus, chunk, 48000, padding, wake, route);
            CHECK(result.ready && result.gap == route.missedDeadline);
            CHECK(std::abs(result.queueMs - delays[i] - base) < .01);
        }
    }
    std::cout << "PASS Capture gaps preserve queued audio, covered wakes, deadline misses and recovery\n";
}

static void testClocks() {
    Timeline bus;
    bus.begin(44100);
    auto now = sec;
    std::vector<Stereo> priming(44100, {.4f, .4f});
    bus.append(priming, now);
    Renderer left, right;
    Mix source{.8f, 64}, delayed{.7f, 64, 155};
    std::array<Stereo, 480> out{};
    double maxDrift = 0;
    int recoveries = 0;
    for (int n = 0; n < 9000; ++n) {
        now += 10 * ms;
        bus.append(std::span(priming).first(441), now);
        auto a = left.render(bus, out, 48000, 240, now, source);
        CHECK(a.ready && !a.gap);
        CHECK(std::abs(a.queueMs - 64) < .1);
        if (n == 1000) delayed.delayMs = 40;
        // Advance one extra render frame every ten callbacks, about 208 ppm fast.
        auto b = right.render(bus, std::span(out).first(n % 10 ? 480 : 479), 48000,
                              0, now + (n % 3 - 1) * ms / 2, delayed);
        CHECK(b.ready && !b.gap);
        CHECK(std::abs(b.ppm) <= 2500);
        if (n > 5000) maxDrift = std::max(maxDrift, std::abs(b.queueMs - 104));
        if (n == 2500 || n == 4800) { right.reset(); ++recoveries; }
    }
    CHECK(recoveries == 2 && maxDrift < 2);
    std::cout << "PASS Two cursors, 44.1 to 48 kHz, 90 s drift, jitter, rejoin, ring wrap, live delay\n";
}

static void testReferenceTracking() {
    // 1 frame every 5 packets is about 417 ppm. A slow reference builds
    // extra queue, a fast one drains it. In both cases the follower should
    // match the reference queue after allowing for its own manual delay.
    for (int change : {-1,1}) {
        Timeline bus;
        bus.begin(48000);
        Time now = sec;
        std::vector<Stereo> history(48000,{.2f,.2f});
        bus.append(history,now);
        Renderer reference, follower;
        Mix base{1.f,64}, follow{1.f,64,45};
        std::array<Stereo,481> out{};
        RenderResult a{}, b{};
        for (int i = 0; i < 1700; ++i) {
            now += 10*ms;
            bus.append(std::span(history).first(480),now);
            a = reference.render(bus,std::span(out).first(480+(i%5 ? 0 : change)),48000,0,now,base);
            follow.followMs = a.offsetMs;
            b = follower.render(bus,std::span(out).first(480),48000,0,now,follow);
            CHECK(a.ready && b.ready && !a.gap && !b.gap);
        }
        double difference = b.queueMs - 45 - a.queueMs;
        if (std::abs(difference) > .08)
            std::cerr << "Reference " << a.queueMs << " ms, adjusted follower " << b.queueMs-45
                      << " ms, difference " << difference << " ms\n";
        CHECK(std::abs(a.queueMs - 64) > .8);
        CHECK(std::abs(difference) <= .08);
    }
    std::cout << "PASS Slow and fast reference clocks, follower tracks within 0.08 ms in simulation\n";
}

static void testFanOut() {
    // Drive all four cursors in sequence on this thread to put a number on
    // the DSP work. This excludes COM, drivers, the UI and actual speakers.
    Timeline bus;
    bus.begin(44100);
    std::array<Stereo,441> source{};
    for (size_t i=0; i<source.size(); ++i) {
        float tone = float(std::sin(tau * 10 * i/source.size())*.2);
        source[i] = {tone,-tone};
    }
    std::array<Renderer,4> outputs;
    std::array<int,4> rates{44100,48000,96000,192000};
    std::array<Stereo,1920> scratch{};
    Time at = sec;
    for (int i=0; i<100; ++i) {
        at += 10*ms;
        bus.append(source,at);
    }
    auto start = clockNow();
    for (int packet=0; packet<200; ++packet) {
        at += 10*ms;
        bus.append(source,at);
        for (int n=0; n<4; ++n) {
            int rate = rates[n];
            auto data = std::span(scratch).first(rate/100);
            auto result = outputs[n].render(bus,data,rate,0,at,{.75f,64,n*105,n});
            CHECK(result.ready && !result.gap && result.peak>.14f && result.peak<.16f);
            CHECK(std::abs(result.queueMs - (64+n*105)) < .05);
            CHECK(data[31].l == -data[31].r);
        }
    }
    std::cout << "PASS Four mixed-rate stereo outputs, 2 s of DSP in "
              << (clockNow()-start)/ms << " ms on one test thread\n";
}

static void testResampling() {
    Timeline bus;
    for (const auto [from, to] : std::array<std::pair<int,int>,5>{
            {{44100,48000},{48000,44100},{48000,48000},{192000,48000},{384000,8000}}}) {
        Resampler filter(from, to);
        bus.begin(from);
        std::vector<Stereo> block(from / 4);
        double wanted = std::min(from, to) * .38, rejected = to * .58;
        for (size_t i = 0; i < block.size(); ++i)
            block[i] = {float(std::sin(tau * wanted * i / from)), float(std::sin(tau * rejected * i / from))};
        bus.append(block, sec);
        auto h = bus.head();
        double error = 0, alias = 0;
        for (int i = 0; i < to / 10; ++i) {
            double at = from * .04 + .43 + double(i) * from / to;
            auto v = filter.sample(bus, h, double(h.start) + at);
            error = std::max(error, std::abs(v.l - std::sin(tau * wanted * at / from)));
            alias = std::max(alias, std::abs(double(v.r)));
        }
        if (error >= .001 || (from > to && rejected < from * .5 && alias >= .001))
            std::cerr << "Filter " << from << " -> " << to << ", peak error " << error
                      << ", out-of-band leakage " << alias << '\n';
        CHECK(error < .001);
        if (from > to && rejected < from * .5) CHECK(alias < .001);
    }
    std::cout << "PASS Band-limited fractional playback, passband accuracy and downsampling rejection\n";
}

static void testTiming() {
    for (int slot = 0; slot < 4; ++slot) {
        double sum = 0;
        for (int i = 0; i < 4800; ++i) {
            auto t = i / 48000.;
            float v = click(t, slot);
            CHECK(std::abs(v) <= .24);
            CHECK(std::abs(v - click(t + 4, slot + 4)) < 1e-5);
            CHECK(std::abs(v * 14 / 24 - click(1 + t, slot)) < 1e-5);
            sum += v * std::sin(tau * pitches[slot] * t);
        }
        CHECK(sum > 25 && click(.5, slot) == 0 && click(-1, slot) == 0);
    }
    for (int hz : {8000, 44100, 48000, 96000, 192000}) {
        std::vector<float> mic(hz);
        int top = probeCeiling(hz);
        CHECK(matchProbe(mic, hz).delayMs == -1);
        for (int i = 0; i < hz; ++i)
            mic[i] = probe(double(i) / hz - .247, false, top) * -.35f + float(.008 * std::sin(i * .573));
        auto hit = matchProbe(mic, hz);
        CHECK(std::abs(hit.delayMs - 247) <= 1 && hit.percent > 80);
        CHECK(matchProbe(mic, hz, 500, true).delayMs == -1);
        for (int i = 0; i < hz; ++i) mic[i] += probe(double(i) / hz - .657, false, top) * .35f;
        CHECK(matchProbe(mic, hz).delayMs == -1);
    }
    ProbeCursor cursor;
    CHECK(cursor.take(-10 * ms, 480, 48000) == -480);
    CHECK(cursor.take(ms / 2, 480, 48000) == 0);
    CHECK(cursor.take(10 * ms - ms / 3, 480, 48000) == 480);
    CHECK(cursor.take(32 * ms, 480, 48000) == 1536);
    CHECK(cursor.take(43 * ms, 480, 48000, true) == 2064);
    CHECK(probe(-.01) == 0 && probe(.14, true) == 0);
    CHECK(pairedArrival({100, 81}, {105, 91}).delayMs == -1);
    CHECK(pairedArrival({0, 91}, {}).delayMs == -1);
    CHECK(pairedArrival({100, 81}, {102, 56}).percent == 56);
    // Direct sound can be weaker than several nearby reflections. A group
    // of echoes must not be mistaken for a different, later speaker.
    for (int rate : {44100, 48000}) {
        std::vector<float> room(rate * probeSpacingMs / 1000);
        Match pair[2];
        for (int direction : {0, 1}) {
            for (int i = 0; i < int(room.size()); ++i) {
                double t = double(i) / rate - 0.1224;
                auto wave = [&](double lag) { return probe(t - lag, direction != 0); };
                room[i] = .017f * (.62f * wave(0) - wave(.0102) + .8f * wave(.0132)
                         + .71f * wave(.0161)) + .006f * float(std::sin(tau * 95 * t));
            }
            pair[direction] = matchProbe(room, rate, probeSearchMs, direction != 0);
            CHECK(std::abs(pair[direction].delayMs - 122) <= 1 && pair[direction].percent >= 35);
        }
        CHECK(std::abs(pairedArrival(pair[0], pair[1]).delayMs - 122) <= 1);
        for (int i = 0; i < int(room.size()); ++i)
            room[i] = probe(double(i)/rate - 1.098, true, probeCeiling(8000)) * .02f;
        CHECK(matchProbe(room, rate, probeSearchMs, true, probeCeiling(8000)).delayMs == 1098);
        for (int i = 0; i < int(room.size()); ++i)
            room[i] = .025f * float(std::sin(i * .41) + std::sin(i * .017));
        CHECK(matchProbe(room, rate).delayMs == -1);
        // Isolated key or mouse transients should neither identify a speaker
        // on their own nor replace the sweep when the two sounds overlap.
        std::fill(room.begin(), room.end(), 0.f);
        for (int time : {49, 191, 315, 391, 647, 929}) {
            int at = time * rate / 1000;
            for (int j = 0; j < rate / 250; ++j)
                room[at+j] += float(.14 * std::exp(-j * 1800. / rate) * std::cos(tau * j * 2100. / rate));
        }
        CHECK(matchProbe(room, rate).delayMs == -1);
        for (int direction : {0, 1}) {
            auto withKeys = room;
            for (int i = 0; i < int(room.size()); ++i)
                withKeys[i] += .021f * probe(double(i) / rate - .290, direction != 0);
            auto result = matchProbe(withKeys, rate, probeSearchMs, direction != 0);
            CHECK(result.delayMs == 290 && result.percent >= 35);
        }
    }
    auto offsets = alignment({{L"a", 14}, {L"b", 185}, {L"c", -1}});
    CHECK(offsets.size() == 2 && offsets[L"a"] == 171 && offsets[L"b"] == 0);
    Settings room;
    room.routes = {{L"a",80,10}, {L"b",80,35}, {L"unmeasured",80,500,true}};
    std::map<Id,int> arrivals{{L"a",14},{L"b",185}};
    auto live = liveAlignment(room,arrivals,{{L"a",63},{L"b",72}});
    CHECK(live.size() == 2 && live.at(L"a") == 196 && !live.at(L"b"));
    CHECK(liveAlignment(room,arrivals,{{L"a",31},{L"b",90}}).empty());
    CHECK(liveAlignment(room,arrivals,{{L"a",82}}).empty());
    room.routes[1].delayMs = maxDelayMs;
    CHECK(liveAlignment(room,arrivals,{{L"a",63},{L"b",72}}).empty());
    room.routes[2].muted = false;
    CHECK(liveAlignment(room,arrivals,{{L"a",63},{L"b",72}}).empty());
    std::cout << "PASS Sync voices and accent, chirp detection, echo rejection and alignment\n";
}

static void testVideo() {
    Settings s;
    s.routes = {{L"a"}, {L"b"}};
    Snapshot snap;
    snap.outputs[L"a"] = {Phase::Playing, 0, 50, 30};
    snap.outputs[L"b"] = {Phase::Playing, 0, 200, 10};
    bool measured{};
    CHECK(estimateVideo(s, snap, measured) == 210 && !measured);
    snap.liveArrivals[L"b"] = 33;
    CHECK(estimateVideo(s,snap,measured) == 233 && measured);
    snap.liveArrivals.clear();
    s.routes[1].measuredMs = 66;
    CHECK(estimateVideo(s, snap, measured) == 266 && measured);
    s.routes[1].muted = true;
    CHECK(estimateVideo(s, snap, measured) == 80 && !measured);
    s.videoTrim = -45;
    CHECK(videoDelay(s, 80) == 35 && videoDelay(s, 30) == 0);
    s.videoAuto = false;
    CHECK(videoDelay(s, 600) == s.videoManual);
    for (int d = 0; d <= maxVideoMs; d += 10) {
        auto b = frameBudget(3840, 2160, d);
        CHECK(int64_t(b.width) * b.height * b.slots * 4 <= 128ll * 1024 * 1024);
        CHECK((b.slots - 1) * 1000 / b.fps >= d);
        for (auto [w,h] : {std::pair{2560,1440}, {3840,2160}, {7680,4320}, {2560,1080},
                           {901,1601}, {16384,1}, {1,16384}}) {
            for (uint64_t bytes : {32ull << 20, 128ull << 20, 512ull << 20, 4096ull << 20}) {
                auto v = overlayBudget(w,h,d,bytes);
                CHECK(v.width > 0 && v.width <= w && v.height > 0 && v.height <= h);
                CHECK(uint64_t(v.width)*v.height*v.slots*4 <= std::min(bytes,maxOverlayHistoryBytes));
                CHECK(v.fps >= 24 && v.fps <= 60 && (v.slots-3)*1000 >= (d+35)*v.fps);
                if (v.width != w || v.height != h) {
                    CHECK(v.fps == 24);
                    CHECK(uint64_t(w)*h*v.slots*4 > std::min(bytes,maxOverlayHistoryBytes));
                }
            }
        }
    }
    // A 444 ms request reserves 530 ms, including headroom for automatic trim.
    CHECK(pictureHistoryMs(444) == 530 && pictureHistoryMs(maxVideoMs) == maxVideoMs);
    auto native = overlayBudget(2560,1440,530,maxOverlayHistoryBytes);
    CHECK(native.width == 2560 && native.height == 1440 && native.fps == 60);
    auto exact = uint64_t(native.width)*native.height*4*native.slots;
    CHECK(overlayBudget(2560,1440,530,exact).fps == 60);
    auto slower = overlayBudget(2560,1440,530,exact-1);
    CHECK(slower.width == 2560 && slower.height == 1440 && slower.fps < 60);
    auto uhd = overlayBudget(3840,2160,530,maxOverlayHistoryBytes);
    CHECK(uhd.width == 3840 && uhd.height == 2160 && uhd.fps == 60);
    auto longest = overlayBudget(2560,1440,maxVideoMs,maxOverlayHistoryBytes);
    CHECK(longest.width == 2560 && longest.height == 1440);
    CHECK(!overlayBudget(2560,1440,530,0).slots);
    auto invalid = overlayBudget(-1,0,-1,viewerHistoryBytes);
    CHECK(invalid.width == 1 && invalid.height == 1 && invalid.fps == 60);
    struct Frame { Time at; };
    std::vector<Frame> frames{{100}, {200}, {350}};
    CHECK(lastDue(frames, 50) == 0 && lastDue(frames, 200) == 2 && lastDue(frames, 900) == 3);
    std::cout << "PASS Picture timing, native 1440p/4K overlays, rate fallback and bounded history through 8K\n";
}

static void testGuide() {
    using namespace nouva::ui;
    Settings current;
    current.setupPending = true;
    std::vector<Device> devices{{L"mic",L"USB microphone",false,true,true},
        {L"c",L"CABLE Output (VB-Audio Virtual Cable)",false,true},
        {L"in",L"CABLE Input (VB-Audio Virtual Cable)",true,true},
        {L"wide",L"CABLE In 16ch (VB-Audio Virtual Cable)",true,true},
        {L"usb",L"Monitor",true,true,true}, {L"bt",L"Wireless",true,true}};
    Setup guide;
    guide.begin(current,{});
    CHECK(!guide.sourceReady({}));
    guide.refresh(devices);
    CHECK(guide.draft.master == 20 && guide.mode == SourceMode::Cable && guide.draft.source == L"c");
    CHECK(!guide.ready(devices) && guide.sourceReady(devices));
    CHECK(!guide.toggle(L"in",devices,current) && !guide.toggle(L"wide",devices,current));
    CHECK(!guide.toggle(L"mic",devices,current) && !guide.toggle(L"absent",devices,current));
    CHECK(guide.toggle(L"usb",devices,current) && guide.toggle(L"bt",devices,current));
    CHECK(guide.canTest(L"usb",devices) && !guide.canTest(L"mic",devices));
    auto keys = guide.outputIds;
    std::reverse(devices.begin(),devices.end());
    guide.refresh(devices);
    CHECK(keys == guide.outputIds && guide.ready(devices));
    guide.select(SourceMode::Loopback,devices);
    CHECK(guide.draft.source == L"usb" && guide.conflict(devices) && !guide.ready(devices));
    CHECK(!guide.canTest(L"usb",devices) && guide.toggle(L"usb",devices,current));
    CHECK(!guide.toggle(L"usb",devices,current) && guide.ready(devices));
    devices[0].active = false;
    guide.refresh(devices);
    CHECK(!guide.ready(devices) && guide.selected(L"bt") && !guide.canTest(L"bt",devices));
    devices[0].active = true;
    guide.select(SourceMode::Recording,devices);
    CHECK(guide.draft.source.empty() && !guide.sourceReady(devices));
    guide.select(SourceMode::Recording,devices,L"mic");
    CHECK(guide.draft.source == L"mic" && guide.ready(devices));
    guide.select(SourceMode::Test,devices);
    CHECK(guide.draft.source.empty() && guide.ready(devices) && current.routes.empty() && current.setupPending);
    auto saved = guide.result(devices);
    CHECK(!saved.setupPending && saved.reference == L"bt" && saved.input == Input::Tone);
    saved.routes[0] = {L"bt",61,137,true,false,42};
    saved.routes.push_back({L"offline",61,98});
    saved.microphone = L"mic";
    saved.labels[L"bt"].alias = L"Lounge";
    saved.master = 71;
    guide.begin(saved,devices);
    CHECK(!guide.canTest(L"bt",devices) && guide.selected(L"offline"));
    CHECK(guide.toggle(L"bt",devices,saved) && guide.toggle(L"bt",devices,saved));
    auto edited = guide.result(devices);
    CHECK(edited.routes.back() == saved.routes.front() && edited.reference == L"bt" && edited.master == 71);
    CHECK(edited.labels.at(L"bt").alias == L"Lounge" && edited.microphone == L"mic");
    devices.resize(2);
    guide.begin(current,devices);
    CHECK(guide.mode == SourceMode::Loopback && guide.draft.source == L"usb");
    devices.resize(1);
    guide.begin(current,devices);
    CHECK(!guide.sourceReady(devices));
    CHECK(playerEnd(L"CABLE-A Output (VB-Audio Cable A)") == L"CABLE-A Input");
    std::cout << "PASS Setup draft, source opt-in, offline selection, feedback, stable IDs and saved calibration\n";
}

static void testSettings() {
    auto temp = fs::current_path() / L"test-settings";
    auto old = temp / L"legacy.json", file = temp / L"native.json";
    wstring err;
    CHECK(loadSettings(file).settings.setupPending);
    CHECK(writeText(temp / L"existing.json", LR"({"Schema":1,"Outputs":[]})", err));
    CHECK(!loadSettings(temp / L"existing.json").settings.setupPending);
    CHECK(writeText(old, LR"({"InputDeviceId":"cable","Outputs":[{"DeviceId":"speaker"}]})", err));
    CHECK(!loadSettings(file,old).settings.setupPending);
    CHECK(writeText(old, LR"({"InputDeviceId":null,"MasterVolumePercent":53.9,
        "CalibrationInputDeviceId":"mic","DeviceProfiles":{"speaker":{"Alias":"Sala \u00f1","IconType":"bookshelf"}},
        "Outputs":[{"DeviceId":"speaker","VolumePercent":64,"DelayMilliseconds":291,"IsTimingMaster":true},
                   {"DeviceId":null},{"DeviceId":"offline"},{"DeviceId":"offline"}]})", err));
    auto load = loadSettings(file, old);
    CHECK(load.fresh && load.writable && load.settings.setupPending && load.settings.routes.size() == 2);
    auto s = load.settings;
    CHECK(s.routes[0].delayMs == 291 && s.master == 54 && s.labels[L"speaker"].alias == L"Sala ñ");
    CHECK(s.labels[L"speaker"].kind == Icon::Pair && s.reference == L"speaker");
    CHECK(!assignable(s, L"offline"));
    s.routes[1].muted = true;
    s.pin = true;
    s.videoTrim = -23;
    CHECK(saveSettings(file, s, err));
    CHECK(loadSettings(file, old).settings == s);
    CHECK(!fs::exists(file.wstring() + L".tmp"));
    fs::create_directory(file.wstring() + L".tmp");
    CHECK(!saveSettings(file, Settings{}, err) && !err.empty());
    CHECK(loadSettings(file).settings == s);
    s.input = Input::Loopback;
    s.source = L"offline";
    normalize(s);
    CHECK(s.routes.size() == 1 && !assignable(s, s.source));
    std::vector<Device> pair{{L"in",L"CABLE Output (VB-Audio Virtual Cable)",false,true},
                             {L"out",L"CABLE Input (VB-Audio Virtual Cable)",true,true},
                             {L"other",L"CABLE-A Input (VB-Audio Cable A)",true,true}};
    s.input = Input::Capture;
    s.source = L"in";
    CHECK(isFeedback(s,L"out",pair) && !isFeedback(s,L"other",pair));
    CHECK(!cablePair(L"Microphone (USB)",L"Headphones (USB)"));
    CHECK(writeText(temp / L"invalid.json", L"{", err));
    CHECK(!loadSettings(temp / L"invalid.json").writable);
    CHECK(writeText(temp / L"future.json",LR"({"Schema":2,"Outputs":[]})",err));
    CHECK(!loadSettings(temp / L"future.json").writable);
    Settings many;
    for (int n=0; n<40; ++n) many.routes.push_back({std::to_wstring(n),150,-1});
    many.labels[L"0"].alias = wstring(120,L'A');
    many.reference = L"38";
    normalize(many);
    CHECK(many.routes.size() == maxRoutes && many.reference == L"0");
    CHECK(many.routes.front().gain == 100 && many.routes.front().delayMs == 0);
    CHECK(many.labels.at(L"0").alias.size() == 80);
    std::cout << "PASS Unicode settings, missing devices, migration, duplicate and loopback guard, failed save\n";
}

static void testSilentLoopback(Audio& audio, const Id& cable) {
    // Only use the exact virtual device selected by testVirtual. Leave an
    // in-use cable alone. No samples are persisted or sent to other outputs.
    winrt::com_ptr<IMMDevice> device;
    winrt::check_hresult(audio::enumerator()->GetDevice(cable.c_str(),device.put()));
    winrt::com_ptr<IAudioSessionManager2> sessions;
    winrt::check_hresult(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,sessions.put_void()));
    winrt::com_ptr<IAudioSessionEnumerator> clients;
    winrt::check_hresult(sessions->GetSessionEnumerator(clients.put()));
    int count = 0;
    winrt::check_hresult(clients->GetCount(&count));
    for (int n = 0; n < count; ++n) {
        winrt::com_ptr<IAudioSessionControl> control;
        winrt::check_hresult(clients->GetSession(n,control.put()));
        AudioSessionState state{};
        winrt::check_hresult(control->GetState(&state));
        if (state == AudioSessionStateActive) {
            std::cout << "SKIP Virtual loopback. Endpoint in use.\n";
            return;
        }
    }
    audio::Stream silent(cable,audio::Flow::Render);
    std::vector<Stereo> zero(silent.size);
    silent.submit(zero,true);
    silent.start();
    Settings route;
    route.master = 0;
    route.input = Input::Loopback;
    route.source = cable;
    audio.update(route,true,false,false);
    int samples = 0;
    auto end = clockNow() + sec;
    while (clockNow() < end) {
        CHECK(WaitForSingleObject(silent.ready,500) == WAIT_OBJECT_0);
        silent.submit(std::span(zero).first(silent.size - silent.padding()),true);
        auto snapshot = audio.snapshot();
        CHECK(!snapshot.active && snapshot.outputs.empty());
        if (snapshot.input.phase == Phase::Playing && snapshot.input.rate == silent.format.hz) ++samples;
    }
    audio.update(route,false,false,false);
    CHECK(samples > 4);
    std::cout << "PASS Event-driven loopback with silent virtual stream, no output routes\n";
}

static void testVirtual(int soakSeconds) {
    Audio audio;
    auto waitUntil = [&](auto predicate, int seconds = 5) {
        Time deadline = clockNow() + seconds * sec;
        do {
            auto s = audio.snapshot();
            if (predicate(s)) return s;
            Sleep(25);
        } while (clockNow() < deadline);
        auto s = audio.snapshot();
        for (auto& [id, m] : s.outputs)
            std::cerr << "phase " << int(m.phase) << " error " << std::hex << m.error
                      << " queue " << std::dec << m.queue << " ms, gaps " << m.gaps << '\n';
        throw std::runtime_error("Virtual audio test timed out");
    };
    auto initial = waitUntil([](const Snapshot& s) { return s.revision > 0; });
    Id cable;
    for (auto& d : initial.devices)
        if (d.active && d.output && d.name == L"CABLE Input (VB-Audio Virtual Cable)") cable = d.id;
    if (cable.empty()) throw std::runtime_error("No active VB-Audio virtual cable for the muted test");
    testSilentLoopback(audio,cable);
    waitUntil([](auto& s){ return s.input.phase == Phase::Idle; });
    Settings config;
    config.input = Input::Tone;
    config.master = 0;
    config.routes = {{cable, 0, 0, true}, {L"missing-output-for-test", 0, 0, true}};
    config.reference = config.routes.back().id;
    auto playing = [&](auto& s) { return s.active == 1 && s.reference == cable; };
    audio.update(config, true, false, true);
    auto first = waitUntil(playing);
    CHECK(first.outputs.at(config.reference).phase == Phase::Missing);
    CHECK(first.outputs.at(cable).peak == 0 && first.beat >= 1);
    auto metrics = first.outputs.at(cable);
    std::cout << "Muted virtual endpoint: " << metrics.rate << " Hz, " << metrics.periodUs
              << " us period, " << metrics.queue << " ms software queue\n";
    config.routes.pop_back();
    config.reference = cable;
    config.routes.front().delayMs = 83;
    audio.update(config, true, false, false);
    auto delayed = waitUntil([&](auto& s) {
        return playing(s) && s.outputs.size() == 1 && s.beat == 0 &&
            std::abs(s.outputs.at(cable).queue - 147) <= 6;
    });
    CHECK(delayed.outputs.at(cable).peak == 0);
    config.routes.clear();
    audio.update(config, true, false, false);
    waitUntil([](auto& s) { return s.outputs.empty() && s.input.phase == Phase::Playing; });
    config.routes = {{cable, 0, 0, true}};
    config.profile = Profile::Live;
    audio.update(config, true, false, true);
    waitUntil(playing);
    audio.refresh();
    auto after = waitUntil([&](auto& s) { return playing(s) && s.beat == 3; });
    auto live = after.outputs.at(cable);
    CHECK(live.peak == 0 && live.queue < 80);
    std::cout << "Live: " << live.periodUs << " us period, " << live.queue
              << " ms software queue, " << live.gaps << " gap(s)\n";
    if (soakSeconds > 0) {
        auto finish = clockNow() + sec * soakSeconds;
        int samples = 0, low = 10000, high = 0, total = 0, unavailable = 0;
        int maxGaps = 0, maxRetries = 0;
        std::cout << "Monitoring muted Live route for " << soakSeconds << " s..." << std::endl;
        while (clockNow() < finish) {
            Sleep(100);
            auto snapshot = audio.snapshot();
            auto m = snapshot.outputs.at(cable);
            CHECK(m.peak == 0);
            maxGaps = std::max(maxGaps, m.gaps + snapshot.input.gaps);
            maxRetries = std::max(maxRetries, m.recoveries + snapshot.input.recoveries);
            if (!playing(snapshot)) { ++unavailable; continue; }
            ++samples;
            total += m.queue;
            low = std::min(low, m.queue);
            high = std::max(high, m.queue);
        }
        std::cout << "Live soak: " << samples << " observations, " << unavailable
                  << " unavailable, min/mean/max queue " << low << "/" << double(total) / std::max(samples, 1)
                  << "/" << high << " ms, " << maxGaps << " gaps, " << maxRetries << " retries\n";
        CHECK(samples && !unavailable && !maxGaps && !maxRetries && high < 80);
    }
    audio.resume();
    waitUntil([&](auto& s) {
        return playing(s) && std::any_of(s.activity.begin(), s.activity.end(), [](const wstring& line) {
            return line.find(L"after sleep") != wstring::npos;
        });
    });
    config.source = L"deliberately-missing-capture-device";
    config.input = Input::Capture;
    audio.update(config,true,false,false);
    auto missing = waitUntil([&](auto& s) {
        return s.input.phase == Phase::Missing && !s.active && s.outputs.contains(cable);
    });
    CHECK(missing.outputs.at(cable).phase == Phase::Priming);
    config.input = Input::Tone;
    config.source.clear();
    config.microphone = L"deliberately-missing-microphone";
    audio.update(config,true,false,false);
    auto recovered = waitUntil(playing);
    audio.measure();
    auto failed = waitUntil([&](auto& s) {
        return s.measurementRevision > recovered.measurementRevision && !s.measuring;
    });
    CHECK(failed.measurements.empty() && failed.message.find(L"Microphone failed") != wstring::npos);
    audio.measure();
    audio.cancelMeasurement();
    auto canceled = waitUntil([&](auto& s) {
        return s.measurementRevision > failed.measurementRevision && !s.measuring && playing(s);
    });
    CHECK(canceled.measurements.empty() && canceled.message.find(L"canceled") != wstring::npos);
    std::cout << "PASS Missing source and recovery, unavailable mic, immediate cancellation, no substitution\n";
    audio.update(config, false, false, false);
    waitUntil([](auto& s) { return s.active == 0 && s.beat == 0 && s.input.phase == Phase::Idle; });
    std::cout << "PASS Muted WASAPI, missing master, live topology, tick, timing change, resume path and stop\n";
}

int main(int argc, char** argv) {
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        testPictureMapping();
        testFormats();
        testPlayback();
        testSilence();
        testStalls();
        testClocks();
        testReferenceTracking();
        testFanOut();
        testResampling();
        testTiming();
        testVideo();
        testGuide();
        testSettings();
        if (argc == 3 && std::string_view(argv[1]) == "--virtual") testVirtual(std::stoi(argv[2]));
        std::cout << "All requested native checks passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
