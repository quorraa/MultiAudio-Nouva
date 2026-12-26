#pragma once
#include "platform.hpp"
#include "setup.hpp"
#include <d2d1.h>
#include <dwrite.h>
#include <winrt/base.h>

namespace nouva::ui {
constexpr int panelWidth = 416;
constexpr int panelHeight = 558;
constexpr int titleHeight = 128;
constexpr int footerHeight = 58;
constexpr int rowHeight = 86;
constexpr int setupWidth = 716;
constexpr int setupHeight = 534;
constexpr int setupRail = 244;
constexpr int setupInset = (setupWidth-setupRail-panelWidth)/2;

struct SetupSize {
    bool wide;
    int width, height;
};
inline SetupSize fitSetup(int width, int height, int dpi) {
    // Use the monitor work area, so a taskbar on any edge stays clear.
    // Respect the Windows text scale even if the body has to scroll.
    float density = std::max(1.f,dpi/96.f);
    auto availableW = std::max(1,int(width*.94f)), availableH = std::max(1,int(height*.94f));
    bool wide = availableW >= setupWidth*density*.94f && width > height*.87f;
    int baseW = wide ? setupWidth : panelWidth, baseH = wide ? setupHeight : panelHeight;
    auto proportional = std::min(width*(wide ? .74f : .88f)/baseW,height*.79f/baseH);
    auto factor = std::clamp(proportional,density,2.35f*density);
    factor = std::min({factor,availableW/float(baseW),availableH/365.f});
    int w = std::clamp(int(std::lround(baseW*factor)),1,availableW);
    int h = std::clamp(int(std::lround(w*float(baseH)/baseW)),1,availableH);
    return {wide,w,h};
}

enum class Page { Mix, Timing, Video, Activity };
enum class Action {
    None, Hide, Pin, Play, Master, MasterNumber, Dim, Source, Add, Route, More, Gain,
    GainNumber, Mute, Solo, Delay, Less, MoreDelay, Tab, Profile, Tick, Mic, Measure,
    Apply, Cancel, VideoMode, VideoTime, VideoNumber, Trim, ResetTrim, ViewerMode, Choose, StopView,
    ShowView, Fullscreen, Rescan, Folder, Export, Logs, Back, Notices, Reveal,
    LiveSync, EndSync, SetupOpen, SetupMode, SetupSource, SetupSpeaker, SetupTest,
    SetupBack, SetupNext, SetupSkip, MixerSettings, CableSite, SoundSettings
};
struct Rect {
    float x, y, w, h;
    bool contains(float a, float b) const { return a >= x && b >= y && a < x + w && b < y + h; }
    D2D1_RECT_F box(float m = 0) const { return {x + m, y + m, x + w - m, y + h - m}; }
    float cx() const { return x + w * .5f; }
    float cy() const { return y + h * .5f; }
};

struct Key {
    Action action{};
    int arg = 0;
    bool operator==(const Key&) const = default;
};

struct Control {
    Key key;
    Rect rect;
    wstring name;
    bool enabled = true;
    bool pressed = false;
    int value = -1;
    int maximum = 100;
    bool slider() const {
        return key.action == Action::Master || key.action == Action::Gain || key.action == Action::VideoTime;
    }
};

struct Ui {
    Settings settings;
    Setup setup;
    bool wide = false;
    Snapshot snapshot;
    Page page = Page::Mix;
    bool play = false, dim = false, tick = false, logs = false;
    bool videoOpen = false, overPlayer = true, dragging = false, measuring = false;
    SyncMode sync = SyncMode::Off;
    int markerPercent = 2;
    int videoEstimate = 64;
    wstring videoStatus, notice, saveError;
    std::array<float, 300> history{};
    size_t historyCursor = 0;
    int scroll = 0, maxScroll = 0;
    float height = panelHeight;
    Key hover{}, focus{};
    std::vector<Control> controls;

    bool twoColumns() const { return setup.active && wide; }
    int width() const { return twoColumns() ? setupWidth : panelWidth; }
    int column() const { return twoColumns() ? setupRail+setupInset : 0; }
    int topHeight() const { return twoColumns() ? 84 : titleHeight; }
    int bottomHeight() const { return twoColumns() ? 76 : footerHeight; }
    wstring sourceName() const;
    bool canStart() const;
    wstring stateText() const;
    const Control* control(Key k) const;
    const Control* hit(float x, float y) const;
    void changePage(Page p) {
        page = p;
        logs = false;
        scroll = 0;
        hover = focus = {};
    }
};

class Surface {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Surface();
    ~Surface();
    void draw(HWND window, Ui& ui);
    void capture(const fs::path& file, Ui& ui, int dpi);
    void reset();
};

}
