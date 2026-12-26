#include "surface.hpp"
#include <wincodec.h>
#include <stdexcept>
#include <tuple>

namespace nouva::ui {
using winrt::com_ptr;
using winrt::check_hresult;
using std::to_wstring;
using Color = unsigned;

namespace {
constexpr Color ink = 0x172239, panel = 0x202e49, white = 0xffffff, paper = 0xfaf9f5;
constexpr Color line = 0xdcdedc, secondary = 0x536178, soft = 0xeceeea, muted = 0xb9c6da;
constexpr Color blue = 0x224dca, pressed = 0xe3eafb, orange = 0xff8058, red = 0xad391f;
constexpr Color green = 0x13705e, mint = 0x80e3bf, dimText = 0x707a89;
constexpr float pad = 18, right = panelWidth - pad;
enum class Glyph {
    Reels, Play, Stop, Pin, Hide, Sound, Muted, Jack, Screen, Arrow, Plus, Minus, Dots, Mix,
    Sync, History, Speaker, Pair, Portable, Headphones, Bar, Check, Folder, Refresh, Back,
    Fullscreen, Cross, Download, Mic, Flag, Clock, Tone
};
using enum Glyph;

inline wstring percent(int n) { return to_wstring(n) + L"%"; }
inline wstring millis(int n) { return to_wstring(n) + L" ms"; }
inline wstring num(size_t i) { return (i < 9 ? L"0" : L"") + to_wstring(i + 1); }

wstring phaseLabel(Phase phase) {
    switch (phase) {
        case Phase::Opening: return L"Opening";
        case Phase::Waiting: return L"Waiting";
        case Phase::Playing: return L"Playing";
        case Phase::Missing: return L"Offline";
        case Phase::Priming: return L"Buffering";
        case Phase::Failed: return L"Retrying";
        case Phase::Blocked: return L"Blocked";
        default: return L"Ready";
    }
}

Glyph deviceGlyph(const Settings& s, const std::vector<Device>& devices, const Id& id) {
    auto* device = findDevice(devices, id);
    auto kind = device ? device->kind : Icon::Auto;
    if (auto it = s.labels.find(id); it != s.labels.end() && it->second.kind != Icon::Auto)
        kind = it->second.kind;
    switch (kind) {
        case Icon::Portable: return Portable;
        case Icon::Pair: return Pair;
        case Icon::Soundbar: return Bar;
        case Icon::Headphones: return Headphones;
        default: return Speaker;
    }
}
}

wstring Ui::sourceName() const {
    if (settings.input == nouva::Input::Tone) return L"Test tone  /  440 Hz";
    if (settings.source.empty()) return L"Choose a source";
    return labelOf(settings, snapshot.devices, settings.source);
}
bool Ui::canStart() const {
    return (!settings.source.empty() || settings.input == nouva::Input::Tone) && !settings.routes.empty();
}
wstring Ui::stateText() const {
    if (setup.active) return setup.step == GuideStep::Source ? L"Setup 1 of 3, choose a source" :
        setup.step == GuideStep::Speakers ? L"Setup 2 of 3, pick your speakers" : L"Setup 3 of 3, review your mix";
    if (measuring) return L"Measuring";
    if (snapshot.checking) return L"Live mic check";
    if (!play) return L"Stopped";
    if (snapshot.input.phase == Phase::Missing) return L"Source offline";
    if (snapshot.input.phase == Phase::Failed) return L"Source retrying";
    if (snapshot.input.phase == Phase::Waiting) return L"Waiting for audio";
    if (snapshot.active == 0) {
        for (auto& entry : snapshot.outputs)
            if (entry.second.phase == Phase::Blocked) return L"Feedback blocked";
        return L"Waiting for output";
    }
    return to_wstring(snapshot.active) + L" / " + to_wstring(settings.routes.size()) + L" active";
}
const Control* Ui::control(Key k) const {
    auto it = std::find_if(controls.begin(), controls.end(), [&](auto& c) { return c.key == k; });
    return it == controls.end() ? nullptr : &*it;
}
const Control* Ui::hit(float x, float y) const {
    for (auto it = controls.rbegin(); it != controls.rend(); ++it)
        if (it->rect.contains(x, y)) return &*it;
    return nullptr;
}

struct Surface::Impl {
    com_ptr<ID2D1Factory> factory;
    com_ptr<IDWriteFactory> words;
    com_ptr<ID2D1HwndRenderTarget> windowTarget;
    com_ptr<ID2D1SolidColorBrush> brush;
    com_ptr<ID2D1StrokeStyle> rounded;
    std::map<std::tuple<int,int,int>, com_ptr<IDWriteTextFormat>> fonts;
    ID2D1RenderTarget* target{};
    Ui* ui{};
    float limit = 0;
    bool scrolling = false;
    float bodyTop = 0, bodyBottom = 0;

    Impl() {
        check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
        check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown**>(words.put())));
        auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        check_hresult(factory->CreateStrokeStyle(props, nullptr, 0, rounded.put()));
    }

    ID2D1Brush* color(Color c) {
        brush->SetColor(D2D1::ColorF(c));
        return brush.get();
    }
    void fill(Rect r, Color c, float radius = 0) {
        if (radius) target->FillRoundedRectangle({r.box(), radius, radius}, color(c));
        else target->FillRectangle(r.box(), color(c));
    }
    void outline(Rect r, Color c, float radius = 5, float width = 1) {
        target->DrawRoundedRectangle({r.box(width / 2), radius, radius}, color(c), width);
    }
    void stroke(float a, float b, float x, float y, Color c, float width = 1) {
        target->DrawLine({a, b}, {x, y}, color(c), width, rounded.get());
    }
    void dot(float a, float b, float r, Color c) {
        target->FillEllipse({{a, b},r,r}, color(c));
    }
    void ring(float a, float b, float r, Color c, float w) {
        target->DrawEllipse({{a, b},r,r},color(c),w);
    }
    void polygon(std::initializer_list<D2D1_POINT_2F> points, Color c) {
        com_ptr<ID2D1PathGeometry> geometry;
        check_hresult(factory->CreatePathGeometry(geometry.put()));
        com_ptr<ID2D1GeometrySink> sink;
        check_hresult(geometry->Open(sink.put()));
        sink->BeginFigure(*points.begin(), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLines(points.begin() + 1, UINT32(points.size() - 1));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check_hresult(sink->Close());
        target->FillGeometry(geometry.get(), color(c));
    }

    void icon(Glyph g, float x, float y, float size, Color c) {
        auto d = size / 20;
        auto xx = [&](float n) { return x + d * (n - 10); };
        auto yy = [&](float n) { return y + d * (n - 10); };
        auto seg = [&](float a, float b, float f, float h, float w = 1.65f) {
            stroke(xx(a), yy(b), xx(f), yy(h), c, w * d);
        };
        auto box = [&](float a, float b, float w, float h, float r = 1.5f) {
            outline({xx(a), yy(b), d*w, d*h}, c, d*r, 1.55f*d);
        };
        auto arc = [&](float a, float b, float r, float begin, float end) {
            auto pos = [&](float angle) {
                return D2D1::Point2F(xx(a) + r*d*std::cos(angle), yy(b) + r*d*std::sin(angle));
            };
            auto prev = pos(begin);
            for (int i = 1; i <= 12; ++i) {
                auto next = pos(begin + (end - begin) * i / 12);
                stroke(prev.x, prev.y, next.x, next.y, c, 1.55f*d);
                prev = next;
            }
        };
        switch (g) {
            case Reels:
                ring(xx(5.1f), y, 3.55f*d, c, 2.4f*d);
                ring(xx(14.9f), y, 3.55f*d, orange, 2.4f*d);
                seg(5,13.6f,15,13.6f,2.1f); break;
            case Play: polygon({{xx(5),yy(3)}, {xx(17),y}, {xx(5),yy(17)}}, c); break;
            case Stop: fill({xx(4),yy(4),12*d,12*d},c,1.5f*d); break;
            case Pin: seg(6,3,14,3); seg(7,3,7,8); seg(13,3,13,8); seg(7,8,4,12);
                seg(4,12,16,12); seg(16,12,13,8); seg(10,12,10,17); break;
            case Hide: seg(5,8,10,13); seg(10,13,15,8); break;
            case Muted: case Sound:
                seg(2,8,5,8); seg(5,8,10,4); seg(10,4,10,16); seg(10,16,5,12); seg(5,12,2,12); seg(2,8,2,12);
                if (g == Sound) { arc(9,10,5,-.78f,.78f); arc(9,10,8,-.85f,.85f); }
                else { seg(14,8,18,12); seg(14,12,18,8); } break;
            case Jack: seg(3,10,13,10); seg(9,6,13,10); seg(9,14,13,10);
                seg(12,3,17,3); seg(17,3,17,17); seg(17,17,12,17); break;
            case Screen: box(1,3,18,12,2); seg(7,18,13,18); break;
            case Arrow: seg(8,5,13,10); seg(13,10,8,15); break;
            case Plus: seg(10,4,10,16); [[fallthrough]];
            case Minus: seg(4,10,16,10); break;
            case Dots: for (float a : {4.f,10.f,16.f}) dot(xx(a),y,1.55f*d,c); break;
            case Glyph::Mix: seg(3,5,17,5); seg(3,10,17,10); seg(3,15,17,15);
                for (int i = 0; i < 3; ++i) dot(xx(i == 1 ? 13.f : 7.f),yy(float(5*(i+1))),2.25f*d,c);
                break;
            case Sync: seg(2,8,2,12); seg(6,3,6,17); seg(10,6,10,14); seg(14,4,14,16); seg(18,8,18,12); break;
            case History: seg(1,11,5,11); seg(5,11,8,3); seg(8,3,12,17); seg(12,17,15,10); seg(15,10,19,10); break;
            case Speaker: box(4,1,12,18,2); dot(x,yy(5.5f),1.25f*d,c); ring(x,yy(12.4f),2.8f*d,c,1.5f*d); break;
            case Pair: box(1,3,8,14); box(11,3,8,14); for (float a : {5.f,15.f}) {
                dot(xx(a),yy(7),.95f*d,c); ring(xx(a),yy(12),1.65f*d,c,1.3f*d);
            } break;
            case Bar: box(1,7,18,6,2); dot(xx(5),y,.9f*d,c); dot(xx(15),y,.9f*d,c); break;
            case Portable: box(4,1,12,18,5); seg(8,7,12,7); seg(10,5,10,9); seg(8,13,12,13); break;
            case Headphones: arc(10,10,7.5f,3.14f,6.28f); box(2,9,5,8); box(13,9,5,8); break;
            case Check: seg(3,10,8,15); seg(8,15,17,5); break;
            case Folder: seg(2,5,8,5); seg(8,5,10,7); seg(10,7,18,7); seg(18,7,18,16);
                seg(18,16,2,16); seg(2,16,2,5); break;
            case Refresh: arc(10,10,6.8f,-1.15f,3.6f); seg(4,7,2,12); seg(4,7,8,10); break;
            case Back: seg(12,4,6,10); seg(6,10,12,16); break;
            case Fullscreen: for (float i : {1.f,-1.f}) for (float j : {1.f,-1.f}) {
                seg(10+7*i,10+7*j,10+3*i,10+7*j); seg(10+7*i,10+7*j,10+7*i,10+3*j);
            } break;
            case Cross: seg(5,5,15,15); seg(5,15,15,5); break;
            case Download: seg(10,2,10,13); seg(6,9,10,13); seg(10,13,14,9); seg(3,16,17,16); break;
            case Mic: box(7,2,6,11,3); arc(10,10,6,0,3.14f); seg(10,16,10,19); break;
            case Flag: seg(5,2,5,18); seg(5,3,16,3); seg(16,3,14,7); seg(14,7,16,11); seg(16,11,5,11); break;
            case Clock: ring(x,y,7.5f*d,c,1.6f*d); seg(10,6,10,10); seg(10,10,14,12); break;
            case Tone: seg(8,14,8,4); seg(8,4,16,2); seg(16,2,16,12); dot(xx(5),yy(14),3*d,c); dot(xx(13),yy(12),3*d,c); break;
        }
    }

    void text(const wstring& label, Rect r, float px, Color c, int weight = 400,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (label.empty() || r.w <= 0) return;
        auto& font = fonts[{int(px*2), weight, int(align)}];
        if (!font) {
            check_hresult(words->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT(weight),
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"en-US", font.put()));
            font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            font->SetTextAlignment(align);
            font->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            com_ptr<IDWriteInlineObject> ellipsis;
            check_hresult(words->CreateEllipsisTrimmingSign(font.get(), ellipsis.put()));
            DWRITE_TRIMMING options{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            font->SetTrimming(&options, ellipsis.get());
        }
        target->DrawTextW(label.data(), UINT32(label.size()), font.get(), r.box(), color(c),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void centered(const wstring& label, Rect r, float px, Color c, int weight = 600) {
        text(label, r, px, c, weight, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    bool region(Key key, Rect r, wstring label, bool enabled = true, bool pressedState = false,
                int value = -1, int maximum = 100) {
        if (scrolling) {
            auto bottom = std::min(r.y + r.h, bodyBottom);
            r.y = std::max(r.y, bodyTop);
            r.h = bottom - r.y;
            if (r.h < 8) return false;
        }
        r.x += ui->column();
        ui->controls.push_back({key, r, std::move(label), enabled, pressedState, value, maximum});
        return enabled && (ui->hover == key || ui->focus == key);
    }
    void button(Key key, Rect r, const wstring& label, bool chosen = false, bool active = true,
                bool strong = false) {
        bool hot = region(key, r, label, active, chosen);
        Color background = !active ? soft : strong ? (hot ? 0x163aaa : blue) :
                           chosen ? ink : hot ? pressed : soft;
        fill(r, background, 6);
        centered(label, r, 13, !active ? dimText : strong || chosen ? white : hot ? blue : ink);
    }

    void symbol(Key key, Rect r, Glyph g, const wstring& label, Color c = secondary, bool active = true,
                bool selected = false, bool dark = false, float px = 18) {
        auto hot = region(key, r, label, active, selected);
        bool mutedButton = g == Muted && selected;
        if (hot || selected) fill(r, dark ? 0x334463 : mutedButton ? 0xffe4da : pressed, 6);
        icon(g, r.cx(), r.cy(), px, !active ? dimText : mutedButton ? red :
             hot || selected ? (dark ? white : blue) : c);
    }

    void level(float x, float y, float width, float amplitude, bool dark) {
        float value = amplitude <= .0001f ? 0.f : std::clamp(1.f + std::log10(amplitude)/3.f, 0.f, 1.f);
        int count = int(width / 5);
        for (int i = 0; i < count; ++i) {
            Color c = i < int(value*count) ? (i >= count - 3 ? orange : dark ? mint : green) :
                      (dark ? 0x43516b : 0xd6dad9);
            fill({x + i*5.f, y, 3.3f, 4}, c);
        }
    }

    void slider(Key key, Rect r, const wstring& name, int value, int maximum, bool dark = false) {
        auto hot = region(key, r, name, true, false, value, maximum);
        float y = r.cy(), x = r.x + 8, w = r.w - 16;
        float end = x + w * std::clamp(value / float(maximum), 0.f, 1.f);
        stroke(x, y, x + w, y, dark ? 0x52607a : 0xc9d0d6, 4);
        if (value > 0) stroke(x, y, end, y, dark ? orange : blue, 4);
        if (hot) dot(end, y, 10, dark ? 0x6f4c47 : 0xcbd6f5);
        dot(end, y, dark ? 7.f : 6.f, dark ? white : blue);
        if (!dark) dot(end, y, 2, paper);
    }


    void setupSidebar() {
        const auto step = int(ui->setup.step);
        const auto h = ui->height;
        fill({0,0,setupRail,h},ink);
        icon(Reels,43,45,34,paper);
        text(L"Nouva",{70,21,144,45},26,white,700);
        text(L"Setup guide",{27,90,190,34},19,paper,600);
        constexpr std::array labels{L"Source",L"Speakers",L"Review"};
        constexpr std::array details{L"Where sound comes from",L"Where you want to hear it",L"Save your mix"};
        float pitch = h < 440 ? 55.f : 66.f;
        for (int i=0; i<3; ++i) {
            float y = 158.f+i*pitch;
            auto c = i<step ? mint : i==step ? orange : muted;
            if (i<2) stroke(41,y+19,41,y+pitch-19,i<step ? mint : 0x51607a,1.4f);
            if (i==step) dot(41,y,14,c);
            else ring(41,y,13,c,1.6f);
            if (i<step) icon(Check,41,y,18,c);
            else centered(to_wstring(i+1),{27,y-15,28,29},13,i==step ? ink : c,700);
            text(labels[i],{67,y-17,151,22},15.5f,i<=step ? white : muted,650);
            text(details[i],{67,y+5,168,21},12,muted,400);
        }
        if (h >= 487) {
            // Two small monitors and a receiver. The rails echo the tray reel mark.
            float baseline = h-106;
            for (float x : {29.f,168.f}) {
                fill({x,baseline-71,47,71},panel,5);
                outline({x,baseline-71,47,71},muted,5,1.5f);
                ring(x+23.5f,baseline-54,5,paper,1.6f);
                ring(x+23.5f,baseline-24,14.5f,paper,1.6f);
                dot(x+23.5f,baseline-24,6,step == 0 ? muted : orange);
            }
            outline({84,baseline-36,76,36},muted,4,1.5f);
            ring(143,baseline-18,9,paper,1.6f);
            stroke(143,baseline-18,147,baseline-22,orange,1.8f);
            for (int i=0; i<5; ++i) {
                float v = i==2 ? 9.f : i%2 ? 5.f : 2.f;
                stroke(96+i*6.f,baseline-18-v,96+i*6.f,baseline-18+v,i<4 ? mint : orange,2.3f);
            }
            stroke(23,baseline+1,221,baseline+1,0x51607a,1.5f);
        }
        text(L"Come back anytime",{27,h-66,198,22},13,paper,600);
        text(L"Press Ctrl + G in Nouva.",{27,h-44,201,21},12.5f,muted);
    }

    void setupTop() {
        int step = int(ui->setup.step);
        constexpr std::array names{L"Choose a source",L"Pick your speakers",L"Review your mix"};
        if (ui->twoColumns()) {
            text(names[step],{pad,23,344,51},28,ink,650);
            symbol({Action::Hide},{371,28,32,34},Hide,L"Hide in tray",secondary,true,false,false,22);
            return;
        }
        fill({0,0,panelWidth,titleHeight},ink);
        icon(Reels,32,25,28,paper);
        text(L"Nouva",{54,7,86,34},20,paper,700);
        stroke(131,17,131,34,0x52607a);
        text(L"Setup guide",{146,9,170,32},13,muted,600);
        symbol({Action::Hide},{369,9,32,32},Hide,L"Hide in tray",white,true,false,true,20);
        text(names[step],{pad,45,380,39},25,white,650);
        constexpr std::array labels{L"Source",L"Speakers",L"Review"};
        constexpr std::array positions{28.f,161.f,310.f};
        for (int i = 0; i < 3; ++i) {
            auto x = positions[i];
            auto c = step > i ? mint : step == i ? orange : muted;
            if (step == i) dot(x,104,10,c);
            else ring(x,104,9,c,1.4f);
            if (step > i) icon(Check,x,104,13,c);
            else centered(to_wstring(i+1),{x-10,93,20,21},11,step == i ? ink : c,700);
            text(labels[i],{x+17,90,78,27},13,step == i ? white : c,600);
            if (i < 2) stroke(x+(i ? 84 : 72),104,positions[i+1]-20,104,step>i ? mint : 0x52607a,1.4f);
        }
    }

    void setupSource(float y) {
        auto& g = ui->setup;
        auto& devices = ui->snapshot.devices;
        bool ready = g.sourceReady(devices);
        constexpr std::array labels{L"VB-CABLE",L"Loopback",L"Input",L"Test tone"};
        constexpr std::array<float,5> edges{18,121,226,302,398};
        fill({pad,y+16,380,38},soft,7);
        for (int i=0; i<4; ++i) {
            Rect r{edges[i]+2,y+18,edges[i+1]-edges[i]-4,34};
            bool selected = int(g.mode) == i;
            bool hot = region({Action::SetupMode,i},r,labels[i],true,selected);
            if (selected || hot) fill(r,selected ? ink : pressed,6);
            centered(labels[i],r,13,selected ? white : hot ? blue : ink);
        }
        auto lineOfText = [&](const wstring& words, float offset, Color c = secondary) {
            text(words,{pad,y+offset,380,23},13.5f,c);
        };
        auto heading = [&](const wstring& words) { text(words,{pad,y+72,380,28},17,ink,650); };
        auto picker = [&](float offset, const wstring& title) {
            Rect r{pad,y+offset,380,63};
            auto name = g.sourceLabel(devices);
            auto hot = region({Action::SetupSource},r,title+L", "+name);
            fill(r,hot ? pressed : white,7);
            outline(r,hot ? blue : 0xbfc7d1,7);
            icon(g.mode == SourceMode::Loopback ? Screen : g.mode == SourceMode::Recording ? Mic : Jack,
                 42,r.cy(),21,blue);
            text(title,{63,r.y+8,296,19},12,secondary,500);
            text(name,{63,r.y+27,302,26},14,ready ? ink : blue,600);
            icon(Hide,377,r.cy(),18,ink);
        };
        if (ui->snapshot.revision == 0 && devices.empty() && g.mode != SourceMode::Test) {
            heading(L"Looking for Windows audio devices");
            lineOfText(L"Connect your speakers or try the built-in test tone.",104);
            button({Action::Rescan},{pad,y+158,186,36},L"Refresh devices");
        } else if (g.mode == SourceMode::Cable && !ready &&
                   std::any_of(devices.begin(),devices.end(),[](auto& d) { return Setup::matches(d,SourceMode::Cable); })) {
            heading(L"Your selected cable is offline");
            lineOfText(L"Reconnect it or choose a different cable below.",104);
            picker(168,L"In Nouva");
            button({Action::Rescan},{pad,y+313,186,36},L"Refresh devices");
        } else if (g.mode == SourceMode::Cable && ready) {
            heading(L"Send your player's audio to Nouva");
            lineOfText(L"Play something so the app appears in Volume mixer.",103);
            lineOfText(L"Set just that app's output to the cable.",125);
            auto input = playerEnd(g.sourceLabel(devices));
            icon(Play,42,y+189,20,blue);
            text(L"In your player",{63,y+164,172,21},12,secondary,500);
            text(input,{63,y+182,176,28},16,ink,650);
            button({Action::MixerSettings},{245,y+169,153,37},L"Open volume mixer");
            stroke(42,y+209,42,y+226,blue,1.6f);
            stroke(38,y+222,42,y+226,blue,1.6f);
            stroke(46,y+222,42,y+226,blue,1.6f);
            picker(236,L"In Nouva");
            lineOfText(L"Press Play in Mix after setup to hear the player.",316);
        } else if (g.mode == SourceMode::Cable) {
            heading(L"VB-CABLE isn't connected");
            lineOfText(L"This optional driver connects a player to Nouva.",104);
            lineOfText(L"For a setup without a driver, choose Loopback",126);
            lineOfText(L"or try Test tone above.",148);
            stroke(pad,y+189,right,y+189,line);
            text(L"Want to use the cable?",{pad,y+201,380,26},15,ink,600);
            lineOfText(L"Get VB-CABLE from VB-Audio, extract it, run its",232);
            lineOfText(L"installer as administrator and restart Windows.",254);
            lineOfText(L"Then reopen Nouva and select VB-CABLE.",276);
            button({Action::CableSite},{pad,y+313,186,36},L"Get VB-CABLE");
            button({Action::Rescan},{212,y+313,186,36},L"Refresh devices");
        } else if (g.mode == SourceMode::Test) {
            heading(L"Try Nouva without a player");
            lineOfText(L"Use a built-in tone to check your speakers.",104);
            lineOfText(L"No extra software or microphone is needed.",126);
            icon(Tone,41,y+203,31,blue);
            text(L"440 Hz test tone",{72,y+176,320,27},17,ink,650);
            text(L"Continuous while Play is on",{72,y+204,320,23},13,secondary);
            stroke(pad,y+253,right,y+253,line);
            lineOfText(L"Start with the volume low. Press Stop after testing.",271);
            lineOfText(L"For music, reopen this guide with Ctrl + G and",293);
            lineOfText(L"choose VB-CABLE or Loopback.",315);
        } else {
            bool loop = g.mode == SourceMode::Loopback;
            heading(loop ? L"Copy what Windows is playing" : L"Use a recording device");
            lineOfText(loop ? L"Choose the device your player is using now." :
                       L"Choose a line input, interface or microphone.",104);
            lineOfText(loop ? L"It keeps playing and may sound ahead of Nouva." :
                       L"Capture starts only when you press Play in Mix.",126);
            picker(168,loop ? L"Current playback device" : L"Recording input");
            if (!ready && !g.draft.source.empty()) lineOfText(L"Device offline. Reconnect it or choose another.",244,red);
            else lineOfText(loop ? L"Add a different speaker in the next step." :
                            L"Keep microphones away from speakers to avoid",244);
            lineOfText(loop ? L"For full control over timing, use VB-CABLE." :
                       ready || g.draft.source.empty() ? L"feedback. Use headphones when possible." : L"",266);
            button({Action::SoundSettings},{pad,y+313,186,36},L"Windows sound");
            button({Action::Rescan},{212,y+313,186,36},L"Refresh devices");
        }
    }

    bool showSpeaker(const Id& id) const {
        auto& g = ui->setup;
        return g.selected(id) || g.eligible(id,ui->snapshot.devices);
    }
    void setupSpeakers(float y) {
        const auto& g = ui->setup;
        const auto& devices = ui->snapshot.devices;
        auto count = g.online(devices);
        bool conflict = g.conflict(devices);
        text(L"Choose one or more outputs. Lower the volume",{pad,y+13,380,23},13.5f,ink);
        text(L"before using Test to play a short tone.",{pad,y+35,380,23},13.5f,ink);
        text(to_wstring(count) + L" connected and selected",{pad,y+72,218,32},13,secondary,600);
        button({Action::Rescan},{264,y+71,134,32},L"Refresh devices");
        bool problem = conflict || !g.sourceReady(devices);
        float row = y+115;
        if (problem) {
            text(!g.sourceReady(devices) ? L"Source offline. Go back to choose another." :
                 L"Clear the source from your speaker selection.",{pad,row,380,28},13,red,600);
            row += 34;
        }
        int shown = 0;
        for (int i=0; i<int(g.outputIds.size()); ++i) {
            const auto& id = g.outputIds[i];
            if (!showSpeaker(id)) continue;
            ++shown;
            float at = row;
            row += 58;
            if (at >= bodyBottom || at+58 <= bodyTop) continue;
            bool checked = g.selected(id);
            bool allowed = g.eligible(id,devices);
            bool test = g.canTest(id,devices);
            bool blocked = isFeedback(g.draft,id,devices);
            auto name = labelOf(g.draft,devices,id);
            auto d = findDevice(devices,id);
            wstring hint = blocked ? L"Source - remove this output" : !allowed ? L"Offline" :
                           checked && !test ? L"Silent in Mix" : d && d->preferred ? L"Windows default" : L"";
            stroke(pad,at+.5f,right,at+.5f,line);
            Rect r{12,at+3,305,52};
            bool hot = region({Action::SetupSpeaker,i},r,name+(hint.empty()?L"":L", "+hint),
                              checked || g.draft.routes.size()<maxRoutes,checked);
            if (hot) fill(r,pressed,6);
            Rect box{19,at+19,20,20};
            if (checked) {
                fill(box,blue,5);
                icon(Check,box.cx(),box.cy(),16,white);
            } else outline(box,secondary,5,1.4f);
            icon(deviceGlyph(g.draft,devices,id),62,at+29,21,secondary);
            text(name,{84,at+(hint.empty()?15.f:6.f),228,26},14,ink,600);
            text(hint,{84,at+29,228,21},12,allowed ? secondary : red);
            Rect testButton{324,at+12,74,34};
            bool lit = region({Action::SetupTest,i},testButton,L"Test "+name+L" with a short tone",test);
            fill(testButton,lit ? blue : test ? pressed : soft,6);
            centered(L"Test",testButton,13,lit ? white : test ? blue : secondary);
        }
        if (!shown) {
            icon(Pair,208,y+160,32,blue);
            centered(L"No other outputs connected",{pad,y+184,380,32},17,ink);
            centered(g.mode == SourceMode::Loopback ? L"Loopback already uses your current device." :
                     L"Connect a speaker or pair Bluetooth headphones.",{pad,y+219,380,24},13,secondary,400);
            centered(L"Check Windows sound, then refresh devices.",{pad,y+242,380,24},13,secondary,400);
            button({Action::SoundSettings},{117,y+288,182,36},L"Windows sound");
        }
    }

    void setupReview(float y) {
        auto& g = ui->setup;
        const auto& devices = ui->snapshot.devices;
        auto& s = g.draft;
        bool ready = g.ready(devices);
        bool audible = std::any_of(s.routes.begin(),s.routes.end(),[&](const Route& r) {
            return g.canTest(r.id,devices);
        });
        icon(g.mode == SourceMode::Test ? Tone : Jack,31,y+41,21,blue);
        text(L"Source",{54,y+15,344,21},12,secondary,500);
        text(g.sourceLabel(devices),{54,y+34,344,25},14,ink,600);
        stroke(pad,y+73,right,y+73,line);
        text(L"Outputs",{pad,y+80,190,29},13,secondary,600);
        text(L"Master " + percent(s.master)+(ui->dim ? L"   Dim on" : L""),
             {208,y+80,190,29},13,ink,600,DWRITE_TEXT_ALIGNMENT_TRAILING);
        float at = y+110;
        for (auto& r : s.routes) {
            auto id = r.id;
            bool ok = g.eligible(id,devices);
            icon(deviceGlyph(s,devices,id),31,at+16,19,ok ? blue : secondary);
            text(labelOf(s,devices,id),{54,at,226,32},13.5f,ink,600);
            text(!ok ? L"Unavailable" : r.muted ? L"Muted" : !g.canTest(id,devices) ? L"Silent" :
                 percent(r.gain)+L"  /  "+millis(r.delayMs),{280,at,118,32},12.5f,ok ? secondary : red,500,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
            at += 32;
        }
        at += 14;
        stroke(pad,at,right,at,line);
        text(!ready ? L"A device changed" : !audible ? L"The mix is silent" : L"After you save",
             {pad,at+14,380,26},16,ready && audible ? ink : red,650);
        text(!ready ? L"Go back and check your source and speakers." :
             !audible ? L"Check mute, solo and volume before playing." :
             g.mode == SourceMode::Cable ? L"Start your player on "+playerEnd(g.sourceLabel(devices))+L". Press Play in Mix." :
             g.mode == SourceMode::Loopback ? L"Start your player, then press Play in Mix." :
             g.mode == SourceMode::Test ? L"Press Play to hear the tone. Press Stop to end it." :
             L"Press Play in Mix to start the recording input.",{pad,at+44,380,23},13.5f,ink);
        text(L"Use Timing if one speaker sounds late.",{pad,at+68,380,23},13.5f,secondary);
        text(L"Find Nouva in the tray next to the clock.",{pad,at+92,380,23},13.5f,secondary);
    }

    void setupBottom() {
        auto& g = ui->setup;
        const auto& devices = ui->snapshot.devices;
        auto y = ui->height-ui->bottomHeight();
        if (ui->twoColumns()) {
            stroke(pad,y+.5f,right,y+.5f,line);
            y += 8;
        } else {
            fill({0,y,panelWidth,footerHeight},0xf0f1ed);
            stroke(0,y+.5f,panelWidth,y+.5f,line);
        }
        Rect skip{12,y+10,102,38};
        bool hot = region({Action::SetupSkip},skip,L"Skip setup");
        centered(L"Skip setup",skip,13,hot ? blue : secondary);
        if (g.step != GuideStep::Source) button({Action::SetupBack},{135,y+10,84,38},L"Back");
        bool first = g.step == GuideStep::Source;
        bool ready = first ? g.sourceReady(devices) : g.ready(devices);
        button({Action::SetupNext},{229,y+10,169,38},first ? L"Choose speakers" :
               g.step == GuideStep::Speakers ? L"Review setup" : L"Save and open Mix",false,ready,true);
    }

    void top() {
        auto& s = ui->settings;
        fill({0,0,panelWidth,titleHeight},ink);
        icon(Reels, 35, 28, 32, paper);
        text(L"Nouva",{60,7,108,39},23,paper,700);
        symbol({Action::Pin},{335,12,30,32},Pin,s.pin ? L"Unpin widget" : L"Keep widget open",
               muted,true,s.pin,true,19);
        symbol({Action::Hide},{369,12,32,32},Hide,L"Hide in tray",white,true,false,true,20);
        Rect transport{220,12,103,34};
        bool running = ui->play || ui->measuring;
        bool allowed = running || ui->canStart();
        auto hot = region({Action::Play},transport,running ? L"Stop playback and measurement" : L"Start playback",allowed);
        fill(transport,!allowed ? 0x35425a : hot ? 0xff9e7e : orange,7);
        auto foreground = allowed ? ink : muted;
        icon(running ? Stop : Play,245,29,17,foreground);
        text(running ? L"Stop" : L"Play",{262,12,58,34},15,foreground,700);
        dot(22,58,3,ui->measuring || ui->snapshot.checking ? orange : ui->play && ui->snapshot.active ? mint : muted);
        text(ui->stateText(),{32,46,167,23},12,muted,500);
        level(220,56,180,ui->snapshot.input.peak,true);
        auto master = ui->dim ? int(std::round(s.master * .1)) : s.master;
        text(L"Master",{pad,78,60,32},13,paper,600);
        slider({Action::Master},{72,78,212,34},L"Master volume",s.master,100,true);
        Rect entry{285,78,56,34};
        if (region({Action::MasterNumber},entry,L"Enter master volume",true,false,s.master)) fill(entry,panel,5);
        centered(percent(s.master),entry,16,white);
        Rect dim{349,80,49,30};
        hot = region({Action::Dim},dim,ui->dim ? L"Restore master volume" :
                     L"Dim output to " + percent(master / 10),true,ui->dim);
        fill(dim,ui->dim ? orange : hot ? 0x475a77 : 0x32415e,6);
        centered(ui->dim ? L"Undo" : L"Dim",dim,12.5f,ui->dim ? ink : paper);
    }

    void bottom() {
        float y = ui->height - footerHeight;
        fill({0,y,panelWidth,footerHeight},0xf0f1ed);
        stroke(0,y+.5f,panelWidth,y+.5f,line);
        constexpr std::array<Glyph,4> icons{Glyph::Mix,Sync,Screen,History};
        constexpr std::array<const wchar_t*,4> names{L"Mix",L"Timing",L"Picture",L"Activity"};
        for (int i = 0; i < 4; ++i) {
            bool chosen = i == int(ui->page);
            Rect rect{i * 104.f,y,104,footerHeight};
            bool hot = region({Action::Tab,i},rect,names[i],true,chosen);
            Color c = chosen || hot ? blue : secondary;
            if (chosen) fill({rect.x + 15,y,74,3},blue);
            icon(icons[i],rect.cx(),y+20,19,c);
            centered(names[i],{rect.x,y+29,104,22},12,c,chosen ? 700 : 500);
            if ((i == 2 && ui->videoOpen) || (i == 1 && (ui->measuring || ui->sync != SyncMode::Off)))
                dot(rect.cx()+16,y+15,3,green);
        }
    }

    void routeRow(const Route& r, int index, float y) {
        auto& s = ui->settings;
        auto& snap = ui->snapshot;
        Metrics metrics;
        if (auto it = snap.outputs.find(r.id); it != snap.outputs.end()) metrics = it->second;
        bool solo = soloActive(s);
        bool offline = metrics.phase == Phase::Missing || metrics.phase == Phase::Failed ||
                       metrics.phase == Phase::Blocked;
        bool silenced = r.muted || (solo && !r.solo);
        bool master = (ui->play && !snap.reference.empty() ? snap.reference : s.reference) == r.id;
        auto label = labelOf(s,snap.devices,r.id);
        auto accent = offline ? red : silenced ? secondary : blue;
        stroke(pad,y+.5f,right,y+.5f,line);
        auto number = num(size_t(index));
        auto glyph = deviceGlyph(s,snap.devices,r.id);
        Rect device{14,y+6,226,32};
        bool hot = region({Action::Route,index},device,L"Change output " + number + L", " + label,!ui->measuring);
        if (hot) fill(device,pressed,6);
        centered(number,{16,y+6,23,32},11,secondary,600);
        icon(glyph,52,y+22,19,accent);
        text(label,{68,y+6,148,32},14,ink,600);
        icon(Hide,226,y+22,14,secondary);
        int trim = snap.liveTrims.contains(r.id) ? snap.liveTrims.at(r.id) : 0;
        auto status = offline ? phaseLabel(metrics.phase) : r.muted ? L"Muted" :
                      silenced ? L"Excluded" : trim ? L"Auto +" + millis(trim) :
                      master ? L"Reference" : phaseLabel(metrics.phase);
        text(status,{243,y+6,75,32},11.5f,offline ? red : master && !silenced ? blue : secondary,600,
             DWRITE_TEXT_ALIGNMENT_TRAILING);
        Rect soloRect{325,y+8,38,28};
        bool over = region({Action::Solo,index},soloRect,L"Solo " + label,true,r.solo);
        if (over || r.solo) fill(soloRect,r.solo ? ink : pressed,4);
        centered(L"Solo",soloRect,11.5f,r.solo ? paper : over ? blue : secondary);
        symbol({Action::More,index},{366,y+7,34,30},Dots,L"Options for " + label,secondary);
        symbol({Action::Mute,index},{14,y+39,33,34},r.muted ? Muted : Sound,
               (r.muted ? L"Unmute " : L"Mute ") + label,r.muted ? red : ink,true,r.muted,false,19);
        slider({Action::Gain,index},{50,y+38,143,32},L"Volume for " + label, r.gain,100);
        level(58,y+70,130,metrics.peak,false);
        Rect gainBox{194,y+38,47,32};
        if (region({Action::GainNumber,index},gainBox,L"Enter volume for " + label,true,false,r.gain))
            fill(gainBox,pressed,5);
        centered(percent(r.gain),gainBox,13,ink);
        fill({249,y+39,149,32},soft,6);
        symbol({Action::Less,index},{249,y+39,34,32},Minus,L"Decrease delay for " + label,ink,
               r.delayMs > 0 && !ui->measuring);
        symbol({Action::MoreDelay,index},{364,y+39,34,32},Plus,L"Increase delay for " + label,ink,
               r.delayMs < maxDelayMs && !ui->measuring);
        Rect amount{283,y+39,81,32};
        hot = region({Action::Delay,index},amount,L"Delay for " + label,!ui->measuring,false,r.delayMs,maxDelayMs);
        if (hot) fill(amount,pressed,4);
        centered(millis(r.delayMs),amount,13.5f,hot ? blue : ink);
    }

    void mixer(float y) {
        auto& s = ui->settings;
        bool hasInput = s.input == nouva::Input::Tone || !s.source.empty();
        auto device = findDevice(ui->snapshot.devices,s.source);
        bool offline = ui->snapshot.input.phase == Phase::Missing || ui->snapshot.input.phase == Phase::Failed ||
                       (s.input != nouva::Input::Tone && hasInput && ui->snapshot.revision && (!device || !device->active));
        Rect src{12,y+7,392,48};
        bool hot = region({Action::Source},src,L"Audio source, " + ui->sourceName(),!ui->measuring);
        if (hot) fill(src,pressed,6);
        icon(s.input == nouva::Input::Tone ? Tone : s.input == nouva::Input::Loopback ? Screen : Jack,
             30,y+31,19,hot || !hasInput ? blue : ink);
        text(!hasInput ? L"Audio source" : offline ? L"Source unavailable" :
             s.input == nouva::Input::Loopback ? L"Playback loopback" : s.input == nouva::Input::Tone ?
             L"Internal source" : L"Capture input",{49,y+8,318,19},11.5f,offline ? red : secondary,500);
        text(ui->sourceName(),{49,y+25,322,24},14,hasInput ? ink : blue,600);
        icon(Hide,386,y+31,18,ink);
        stroke(0,y+60.5f,panelWidth,y+60.5f,line);
        text(L"Outputs",{pad,y+62,100,32},13,secondary,600);
        Rect add{281,y+63,119,28};
        hot = region({Action::Add},add,L"Add output",!ui->measuring && s.routes.size() < maxRoutes);
        if (hot) fill(add,pressed,5);
        icon(Plus,305,y+77,15,blue);
        text(L"Add output",{320,y+63,80,28},13,blue,600);
        if (s.routes.empty()) {
            float center = y + 177;
            icon(Pair,panelWidth/2,center,42,blue);
            centered(L"Connect your first speaker",{12,center+32,392,30},18,ink);
            centered(L"Set up your source and test each speaker.",{12,center+64,392,21},13,secondary,400);
            button({Action::SetupOpen},{133,center+105,150,36},L"Setup guide",false,true,true);
        } else {
            for (int i = 0; i < int(s.routes.size()); ++i) {
                float topY = y + 95 + rowHeight * float(i);
                if (topY >= bodyBottom || topY + rowHeight <= bodyTop) continue;
                const auto& r = s.routes[i];
                if (topY < bodyTop - 16) {
                    // A cropped row must never leave an anonymous gain slider.
                    float left = topY + rowHeight - bodyTop;
                    if (left < 23) continue;
                    auto name = labelOf(s,ui->snapshot.devices,r.id);
                    Rect summary{12,bodyTop,392,left};
                    if (region({Action::Reveal,i},summary,L"Show controls for " + name)) fill(summary,pressed,5);
                    text(name,{pad,bodyTop,216,left},13,secondary,600);
                    text(percent(r.gain) + L"   /   " + millis(r.delayMs),
                         {234,bodyTop,164,left},12,secondary,500,DWRITE_TEXT_ALIGNMENT_TRAILING);
                } else routeRow(r,i,topY);
            }
        }
    }

    void timing(float y) {
        auto& s = ui->settings;
        auto& snap = ui->snapshot;
        text(L"Audio buffer",{pad,y+9,160,28},15,ink,600);
        text(L"Target " + millis(queueMs(s.profile)),{211,y+9,187,28},12.5f,secondary,500,
             DWRITE_TEXT_ALIGNMENT_TRAILING);
        for (int i = 0; i < 3; ++i)
            button({Action::Profile,i},{pad + i*129.f,y+44,122,32},profileName(Profile(i)),
                    int(s.profile)==i,!ui->measuring);
        text(s.profile == Profile::Live ? L"Shortest queue. Switch to Music if sound breaks up." :
             s.profile == Profile::Music ? L"Balanced buffering for everyday listening." :
             L"Extra headroom for dropouts and busy PCs.",{pad,y+80,380,23},12.5f,secondary);
        y -= 5;
        stroke(pad,y+112.5f,right,y+112.5f,line);
        text(L"Four-beat check",{pad,y+119,172,27},14,ink,600);
        for (int i = 0; i < 4; ++i) {
            auto lit = ui->tick && snap.beat == i+1;
            dot(197 + i*18.f,y+133,lit ? 5.f : 3.5f,lit ? blue : 0xc0c8d1);
        }
        button({Action::Tick},{283,y+117,115,32},ui->tick ? L"Stop clicks" : L"Play clicks",
               ui->tick,ui->play && !ui->measuring);
        text(ui->play ? L"Add delay to the speaker you hear first." : L"Play audio to compare speaker clicks.",
             {pad,y+148,380,24},12.5f,secondary);
        y -= 6;
        stroke(pad,y+179.5f,right,y+179.5f,line);
        text(L"Room measurement",{pad,y+185,260,27},15,ink,600);
        bool live = ui->sync != SyncMode::Off;
        if (ui->measuring || snap.checking) level(274,y+199,121,snap.micPeak,false);
        auto mic = s.microphone.empty() ? L"Select microphone" : labelOf(s,snap.devices,s.microphone);
        auto* device = findDevice(snap.devices,s.microphone);
        bool validMic = device && device->active && !device->output;
        bool hot = region({Action::Mic},{pad,y+214,226,33},L"Room microphone, " + mic,!ui->measuring && !live);
        fill({pad,y+214,226,33},hot ? pressed : soft,6);
        icon(Mic,31,y+230,17,secondary);
        text(mic,{48,y+214,164,33},13,validMic || s.microphone.empty() ? ink : red,500);
        icon(Hide,228,y+230,16,ink);
        Rect mode{252,y+214,146,33};
        auto label = !live ? L"Live sync off" : ui->sync == SyncMode::Align ? L"Auto-align" : L"Monitor only";
        hot = region({Action::LiveSync},mode,label,!ui->measuring,live);
        fill(mode,live ? ink : hot ? pressed : soft,6);
        text(label,{265,y+214,106,33},13,live ? white : ink,600);
        icon(Hide,382,y+230,16,live ? white : ink);
        auto anyAudible = std::any_of(s.routes.begin(),s.routes.end(),[&](auto& r) {
            auto* d = findDevice(snap.devices,r.id);
            return d && d->active && routeGain(s,r,ui->dim)>0 && !isFeedback(s,r.id,snap.devices);
        });
        y -= 4;
        if (ui->measuring) button({Action::Cancel},{pad,y+259,380,34},L"Cancel measurement",false,true,true);
        else if (live) {
            button({Action::EndSync},{pad,y+259,186,34},L"Stop live sync",false,true,true);
            text(L"Probe level  " + percent(ui->markerPercent),{214,y+259,184,34},13,secondary,500,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        else {
            button({Action::Measure},{pad,y+259,186,34},L"Measure",false,validMic && anyAudible,true);
            button({Action::Apply},{212,y+259,186,34},snap.measurements.size() == 1 ? L"Use for picture" :
                   L"Apply delays",false,!snap.liveResults && !snap.measurements.empty());
        }
        text(snap.message.empty() ? (!s.microphone.empty() && !validMic ? L"Microphone offline. Choose a connected input." :
             !snap.measurements.empty() ? L"Review the matches before applying." :
             L"Each speaker plays a short rising and falling sweep.") : snap.message,
             {pad,y+296,382,20},12.5f,secondary);
        auto proposed = live ? liveAlignment(s,snap.measurements,snap.confidence) : alignment(snap.measurements);
        if (proposed.empty()) {
            text(L"Place the mic where you listen. Nothing is recorded to disk.",
                 {pad,y+323,382,25},12,secondary);
        } else {
            const bool aligned = ui->sync == SyncMode::Align;
            auto caption = aligned ? L"Session trim" : live ? L"Possible trim" :
                           proposed.size() == 1 ? L"Use" : L"Proposed delay";
            text(L"Speaker",{pad,y+316,151,19},11.5f,secondary,600);
            text(L"Arrival / confidence",{174,y+316,122,19},11.5f,secondary,600);
            text(caption,{296,y+316,102,19},11.5f,secondary,600,DWRITE_TEXT_ALIGNMENT_TRAILING);
            for (auto& r : s.routes) {
                if (!proposed.contains(r.id)) continue;
                int delay = aligned && snap.liveTrims.contains(r.id) ? snap.liveTrims.at(r.id) : proposed.at(r.id);
                text(labelOf(s,snap.devices,r.id),{pad,y+335,151,22},12.5f,ink,600);
                text(millis(snap.measurements.at(r.id)) + L"  /  " + percent(snap.confidence.at(r.id)),
                     {174,y+335,122,22},12,secondary);
                text(!live && proposed.size() == 1 ? L"Picture" : L"+" + millis(delay),
                     {296,y+335,102,22},12.5f,blue,600,DWRITE_TEXT_ALIGNMENT_TRAILING);
                y += 23;
            }
        }
    }


    void video(float y) {
        const auto& s = ui->settings;
        int applied = videoDelay(s,ui->videoEstimate);
        text(L"Picture delay",{pad,y+10,213,31},17,ink,600);
        Rect time{261,y+8,137,37};
        if (region({Action::VideoNumber},time,L"Enter picture delay",true,false,applied,maxVideoMs))
            fill(time,pressed,5);
        text(millis(applied),{264,y+7,130,38},22,blue,600,DWRITE_TEXT_ALIGNMENT_TRAILING);
        button({Action::VideoMode,0},{pad,y+51,186,32},L"Follow speakers",s.videoAuto);
        button({Action::VideoMode,1},{212,y+51,186,32},L"Fixed delay",!s.videoAuto);
        slider({Action::VideoTime},{14,y+88,388,31},L"Picture delay",applied,maxVideoMs);
        auto explanation = ui->snapshot.measured ? L"Mic estimate " : L"Estimated path ";
        text(s.videoAuto ? explanation + millis(ui->videoEstimate) + L"    /    Trim " +
            (s.videoTrim > 0 ? L"+" : L"") + millis(s.videoTrim) :
            L"Fixed timing stays put when speakers change.",{pad,y+118,380,23},12.5f,secondary);
        button({Action::Trim,-10},{pad,y+148,67,30},L"-10");
        button({Action::Trim,-1},{91,y+148,60,30},L"-1");
        button({Action::ResetTrim},{157,y+148,102,30},L"Reset");
        button({Action::Trim,1},{265,y+148,60,30},L"+1");
        button({Action::Trim,10},{331,y+148,67,30},L"+10");
        stroke(pad,y+194.5f,right,y+194.5f,line);
        button({Action::ViewerMode,0},{pad,y+208,186,32},L"Over player",ui->overPlayer);
        button({Action::ViewerMode,1},{212,y+208,186,32},L"Separate viewer",!ui->overPlayer);
        if (ui->videoOpen) {
            text(ui->videoStatus,{pad,y+243,380,23},12.5f,green);
            if (ui->overPlayer) {
                button({Action::ShowView},{pad,y+271,186,34},L"Show player",false,true,true);
                button({Action::StopView},{212,y+271,186,34},L"Stop viewer");
                text(L"Use the player's controls, including full screen.",{pad,y+310,380,21},12.5f,secondary);
                text(L"Open Picture from the tray to adjust the delay.",{pad,y+331,380,21},12.5f,secondary);
            } else {
                button({Action::ShowView},{pad,y+271,119,34},L"Show viewer",false,true,true);
                button({Action::Fullscreen},{144,y+271,125,34},L"Full screen");
                button({Action::StopView},{276,y+271,122,34},L"Stop viewer");
                text(L"Arrows adjust by 10 ms. Hold Ctrl for 1 ms.",{pad,y+310,380,21},12.5f,secondary);
                text(L"Shift + right-click returns here. F11 toggles full screen.",{pad,y+331,380,21},12.5f,secondary);
            }
        } else {
            text(ui->overPlayer ? L"Delay the picture and use the player's own controls." :
                 L"Watch a delayed copy you can move to another screen.",{pad,y+247,380,26},13,ink);
            button({Action::Choose},{pad,y+283,380,36},L"Choose a window",false,true,true);
            text(ui->videoStatus.empty() ? L"Protected video may appear black. Keep the source open." :
                 ui->videoStatus,{pad,y+326,381,23},12,ui->videoStatus.empty()?secondary:red);
        }
    }

    void activity(float y) {
        const auto& s = ui->settings;
        const auto& snap = ui->snapshot;
        if (ui->logs) {
            symbol({Action::Back},{12,y+11,30,30},Back,L"Back to activity");
            text(L"Session log",{49,y+10,200,32},16,ink,600);
            button({Action::Export},{291,y+10,107,32},L"Export log");
            if (snap.activity.empty()) text(L"No events yet.",{pad,y+56,380,27},13,secondary);
            for (auto it = snap.activity.rbegin(); it != snap.activity.rend(); ++it) {
                if (y+49 > bodyBottom) break;
                stroke(pad,y+52.5f,right,y+52.5f,line);
                text(*it,{pad,y+53,380,31},12.5f,ink);
                y += 32;
            }
            return;
        }
        text(L"Input history",{pad,y+8,230,33},15,ink,600);
        text(L"30 seconds  /  dBFS",{212,y+8,186,33},12,secondary,500,DWRITE_TEXT_ALIGNMENT_TRAILING);
        Rect graph{pad,y+46,380,75};
        fill(graph,ink,6);
        for (int i = 0; i < 3; ++i) {
            float a = y+58.5f + i*24;
            stroke(53,a,387,a,0x42506a);
            text(to_wstring(-i*24),{24,a-10,24,20},10.5f,muted,500,DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        for (size_t i = 0; i < ui->history.size(); ++i) {
            float p = ui->history[(ui->historyCursor+i)%ui->history.size()];
            if (p <= 0) continue;
            float a = std::clamp(20.f*std::log10(p),-56.f,0.f);
            fill({54+float(i)*1.11f,y+58-a,1.15f,57+a},mint);
        }
        button({Action::Rescan},{pad,y+135,130,33},L"Refresh devices");
        button({Action::Logs},{154,y+135,111,33},L"Session log");
        button({Action::Folder},{271,y+135,127,33},L"Settings folder");
        y -= 5;
        text(L"Output health",{pad,y+181,223,30},15,ink,600);
        text(L"Queue  /  Rate  /  Gaps",{204,y+181,194,30},12,secondary,500,DWRITE_TEXT_ALIGNMENT_TRAILING);
        if (s.routes.empty())
            text(L"Add an output in Mix to see its timing.",{pad,y+213,380,36},13,secondary);
        for (auto& r : s.routes) {
            auto it = snap.outputs.find(r.id);
            auto m = it == snap.outputs.end() ? Metrics{} : it->second;
            stroke(pad,y+214.5f,right,y+214.5f,line);
            text(labelOf(s,snap.devices,r.id),{pad,y+220,175,22},13,ink,600);
            auto values = millis(m.queue)+L"  /  "+to_wstring(m.trimPpm)+L" ppm  /  "+to_wstring(m.gaps);
            text(m.phase == Phase::Playing ? values : phaseLabel(m.phase),
                 {193,y+220,205,22},12.5f,m.gaps ? red : ink,500,DWRITE_TEXT_ALIGNMENT_TRAILING);
            auto details = m.error ? errorText(m.error) : m.rate ?
                to_wstring(m.rate) + L" Hz    /    " + to_wstring(m.periodUs) + L" us    /    " +
                to_wstring(m.recoveries) + L" retries" : m.phase == Phase::Blocked ?
                L"Choose a different output to avoid feedback." : L"Waiting for playback";
            text(details,{pad,y+241,380,21},12,secondary);
            y += 51;
        }
    }

    void paint(ID2D1RenderTarget* rt, Ui& data) {
        ui = &data;
        target = rt;
        data.controls.clear();
        brush = nullptr;
        check_hresult(rt->CreateSolidColorBrush(D2D1::ColorF(ink),brush.put()));
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(paper));
        bodyTop = float(data.topHeight());
        bodyBottom = data.height - data.bottomHeight();
        auto notice = !data.saveError.empty() ? data.saveError : data.notice;
        if (!notice.empty()) bodyBottom -= 34;
        float content = 0;
        auto& guide = data.setup;
        if (guide.active) {
            content = 364;
            if (guide.step == GuideStep::Speakers) {
                auto count = std::count_if(guide.outputIds.begin(),guide.outputIds.end(),
                    [&](const Id& id) { return showSpeaker(id); });
                content = count ? 125 + 58.f * float(count) : 340.f;
                if (guide.conflict(data.snapshot.devices) || !guide.sourceReady(data.snapshot.devices)) content += 34;
            } else if (guide.step == GuideStep::Review)
                content = 256.f + 32.f * float(guide.draft.routes.size());
        } else switch (data.page) {
            case Page::Mix: content = data.settings.routes.empty() ? 350.f :
                104.f + rowHeight*float(data.settings.routes.size()); break;
            case Page::Timing: content = 326.f + (data.snapshot.measurements.empty() ?
                21.f : 23.f*float(data.snapshot.measurements.size())); break;
            case Page::Video: content = 360; break;
            case Page::Activity: content = data.logs ? 102.f + 32.f*float(data.snapshot.activity.size()) :
                218.f + 51.f*float(std::max<size_t>(1,data.settings.routes.size())); break;
        }
        limit = bodyBottom - bodyTop;
        ui->maxScroll = std::max(0,int(std::ceil(content - limit)));
        ui->scroll = std::clamp(ui->scroll,0,ui->maxScroll);
        if (data.twoColumns()) {
            setupSidebar();
            rt->SetTransform(D2D1::Matrix3x2F::Translation(float(data.column()),0));
        }
        if (guide.active) setupTop(); else top();
        scrolling = true;
        rt->PushAxisAlignedClip({0,bodyTop,panelWidth,bodyBottom},D2D1_ANTIALIAS_MODE_ALIASED);
        float y = bodyTop - ui->scroll;
        if (guide.active) {
            switch (guide.step) {
                case GuideStep::Source: setupSource(y); break;
                case GuideStep::Speakers: setupSpeakers(y); break;
                case GuideStep::Review: setupReview(y); break;
            }
        } else switch (ui->page) {
            case Page::Mix: mixer(y); break;
            case Page::Timing: timing(y); break;
            case Page::Video: video(y); break;
            case Page::Activity: activity(y); break;
        }
        rt->PopAxisAlignedClip();
        scrolling = false;
        if (ui->maxScroll) {
            float length = std::max(26.f, (limit - 12) * limit / content);
            fill({409,bodyTop+6 + (limit - 12-length) * ui->scroll / ui->maxScroll,3,length},0x9aa6b3,1.5f);
        }
        if (!notice.empty()) {
            fill({0,bodyBottom,panelWidth,34},data.saveError.empty() ? pressed : 0xffe4da);
            text(notice,{pad,bodyBottom,351,34},12,data.saveError.empty() ? ink : red,600);
            symbol({Action::Notices},{372,bodyBottom+2,30,30},data.saveError.empty()?Cross:Refresh,
                   data.saveError.empty() ? L"Dismiss notice" : L"Retry saving");
        }
        if (guide.active) setupBottom(); else bottom();
        if (data.twoColumns()) rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (const auto* control = data.control(data.focus))
            outline(control->rect,!data.twoColumns() && control->rect.y < bodyTop ? white : blue,5,1.75f);
        auto hr = rt->EndDraw();
        brush = nullptr;
        if (hr == D2DERR_RECREATE_TARGET) windowTarget = nullptr;
        else check_hresult(hr);
    }
};

Surface::Surface() : impl(std::make_unique<Impl>()) {}
Surface::~Surface() = default;
void Surface::reset() { impl->windowTarget = nullptr; }

void Surface::draw(HWND window, Ui& ui) {
    auto& rt = impl->windowTarget;
    RECT client{};
    GetClientRect(window, &client);
    auto size = D2D1::SizeU(client.right,client.bottom);
    if (!size.width || !size.height) return;
    if (!rt) {
        auto props = D2D1::HwndRenderTargetProperties(window,size,D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        check_hresult(impl->factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),props,rt.put()));
    } else {
        auto last = rt->GetPixelSize();
        if (last.width != size.width || last.height != size.height)
            check_hresult(rt->Resize(size));
    }
    auto dpi = float(size.width) * 96 / ui.width();
    rt->SetDpi(dpi,dpi);
    ui.height = float(size.height) * 96 / dpi;
    impl->paint(rt.get(),ui);
}

void Surface::capture(const fs::path& file, Ui& ui, int dpi) {
    com_ptr<IWICImagingFactory> wic;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(wic.put())));
    UINT width = MulDiv(ui.width(),dpi,96), height = MulDiv(int(ui.height),dpi,96);
    com_ptr<IWICBitmap> bitmap;
    check_hresult(wic->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,bitmap.put()));
    com_ptr<ID2D1RenderTarget> rt;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),float(dpi),float(dpi));
    check_hresult(impl->factory->CreateWicBitmapRenderTarget(bitmap.get(),props,rt.put()));
    impl->paint(rt.get(),ui);
    com_ptr<IWICStream> stream;
    check_hresult(wic->CreateStream(stream.put()));
    check_hresult(stream->InitializeFromFilename(file.c_str(),GENERIC_WRITE));
    com_ptr<IWICBitmapEncoder> encoder;
    check_hresult(wic->CreateEncoder(GUID_ContainerFormatPng,nullptr,encoder.put()));
    check_hresult(encoder->Initialize(stream.get(),WICBitmapEncoderNoCache));
    com_ptr<IWICBitmapFrameEncode> frame;
    check_hresult(encoder->CreateNewFrame(frame.put(),nullptr));
    check_hresult(frame->Initialize(nullptr));
    check_hresult(frame->WriteSource(bitmap.get(),nullptr));
    check_hresult(frame->Commit());
    check_hresult(encoder->Commit());
}

} // namespace nouva::ui
