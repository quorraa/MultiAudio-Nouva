#pragma once
#include "platform.hpp"
#include <functional>

namespace nouva {
// The viewer never owns the browser and never opens an audio session.
// Only a window explicitly selected by the listener is captured.
class Viewer {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Viewer();
    ~Viewer();
    Viewer(const Viewer&) = delete;
    bool choose(HWND owner, POINT where, int delay, bool overPlayer);
    bool start(HWND source, int delay, bool overPlayer = false);
    bool setOverPlayer(bool enabled);
    void stop();
    void setDelay(int ms);
    void show();
    void fullscreen();
    bool open() const;
    wstring status() const;
    int presented() const;
    int frameAgeMs() const;
#ifdef NOUVA_VIEWER_TEST
    HWND testHandle() const;
    double testBarFraction() const;
    SIZE testHistorySize() const;
    uint64_t testHistoryBytes() const;
    void testLimitHistory(uint64_t bytes);
    std::vector<uint32_t> testOutputPatch(RECT rect) const;
#endif
    std::function<void(int)> adjust;
    std::function<void()> showControls;
};
}
