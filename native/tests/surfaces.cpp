#include "surface.hpp"
#include "accessibility.hpp"
#include <iostream>
#include <set>
#include <stdexcept>
using namespace nouva;
using namespace nouva::ui;

// Synthetic UI fixtures. This test never enumerates or opens real devices.
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc != 2 || !fs::path(argv[1]).is_absolute()) return 2;
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        auto directory = fs::path(argv[1]);
        fs::create_directories(directory);
        Surface surface;
        Ui u;
        auto render = [&](const wchar_t* name, int dpi = 96) {
            surface.capture(directory / name,u,dpi);
            if (u.setup.active) {
                if (u.control({Action::Play}) || !u.control({Action::SetupSkip}) || !u.control({Action::SetupNext}) ||
                    (u.setup.step != GuideStep::Source && !u.control({Action::SetupBack})))
                    throw std::runtime_error("Incorrect setup navigation or exposed transport");
            } else if (!u.control({Action::Play}) || !u.control({Action::Master}) || !u.control({Action::Tab,3}))
                throw std::runtime_error("Transport or activity unavailable");
            std::set<std::pair<Action,int>> unique;
            for (const auto& c : u.controls) {
                if (!unique.emplace(c.key.action,c.key.arg).second || c.name.empty())
                    throw std::runtime_error("Duplicate or unlabelled control");
                auto r = c.rect;
                if (r.x < 0 || r.y < 0 || r.x+r.w > u.width() || r.y+r.h > u.height ||
                    u.hit(r.cx(),r.cy()) != &c)
                    throw std::runtime_error("Obstructed or out of bounds control");
            }
        };
        render(L"empty.png");
        if (!u.control({Action::SetupOpen})) throw std::runtime_error("Empty mixer lost setup entry");
        for (int width : {640,800,1024,1280,1366,1920,2560,3840,5120})
            for (int height : {420,600,720,1024,1440,2160,2800})
                for (int dpi : {96,120,144,192,240}) {
                    auto size = fitSetup(width,height,dpi);
                    auto logicalHeight = size.height * float(size.wide ? setupWidth : panelWidth) / size.width;
                    if (size.width > width || size.height > height || logicalHeight < 362)
                        throw std::runtime_error("Guide does not fit work area");
                }
        if (!fitSetup(1920,1040,96).wide || fitSetup(640,1000,120).wide ||
            fitSetup(2560,1380,96).width <= fitSetup(1366,728,96).width)
            throw std::runtime_error("Setup does not respond to desktop size");
        u.wide = true;
        u.height = setupHeight;
        auto& devices = u.snapshot.devices;
        devices = {{L"cable",L"CABLE Output (VB-Audio Virtual Cable)",false,true},
                   {L"in",L"CABLE Input (VB-Audio Virtual Cable)",true,true},
                   {L"desk",L"Desk monitors",true,true,true,Icon::Pair},
                   {L"wireless",L"Living room",true,true,false,Icon::Portable},
                   {L"studio",L"Studio headphones",true,true,false,Icon::Headphones}};
        auto& g = u.setup;
        g.begin(u.settings,devices);
        render(L"setup-source.png");
        render(L"setup-cable-2x.png",192);
        g.step = GuideStep::Speakers;
        render(L"setup-pick-2x.png",192);
        if (u.control({Action::SetupSpeaker,0}) || u.control({Action::SetupNext})->enabled)
            throw std::runtime_error("Unsafe cable return or empty selection");
        g.toggle(L"desk",devices,u.settings);
        render(L"setup-first-2x.png",192);
        g.toggle(L"wireless",devices,u.settings);
        render(L"setup-speakers.png");
        render(L"setup-speakers-2x.png",192);
        if (!u.control({Action::SetupTest,1})->enabled || u.control({Action::SetupTest,3})->enabled)
            throw std::runtime_error("Wrong speaker test target");
        g.step = GuideStep::Review;
        render(L"setup-review.png");
        render(L"setup-review-2x.png",192);
        if (u.maxScroll) throw std::runtime_error("Standard guide should fit");
        auto configured = g.result(devices);
        devices[0].active = false;
        render(L"setup-disconnect.png");
        if (u.control({Action::SetupNext})->enabled) throw std::runtime_error("Source disconnected before save");
        g.step = GuideStep::Source;
        render(L"setup-no-cable.png");
        render(L"setup-no-cable-2x.png",192);
        g.select(SourceMode::Loopback,devices);
        render(L"setup-loopback.png");
        render(L"setup-loopback-2x.png",192);
        g.step = GuideStep::Speakers;
        render(L"setup-conflict.png");
        g.step = GuideStep::Source;
        g.select(SourceMode::Recording,devices);
        render(L"setup-recording.png",144);
        if (u.control({Action::SetupNext})->enabled) throw std::runtime_error("Unexpected automatic capture");
        g.select(SourceMode::Test,devices);
        render(L"setup-test.png");
        u.wide = false;
        u.height = panelHeight;
        render(L"setup-portrait.png");
        u.height = 365;
        u.scroll = 4000;
        render(L"setup-short.png",144);
        g.step = GuideStep::Speakers;
        for (int n=0; n<16; ++n)
            devices.push_back({L"device"+std::to_wstring(n),L"Speaker with an exceptionally long title in Windows",true,true});
        g.refresh(devices);
        u.scroll = 4000;
        u.wide = true;
        render(L"setup-many.png",144);
        if (!u.control({Action::SetupSpeaker,int(g.outputIds.size())-1}))
            throw std::runtime_error("Last setup device unreachable");
        u = {};
        u.settings = configured;
        u.snapshot.devices = {{L"cable",L"CABLE Output (VB-Audio Virtual Cable)",false,true},
                              {L"desk",L"Desk monitors",true,true,true,Icon::Pair},
                              {L"wireless",L"Living room",true,true,false,Icon::Portable}};
        render(L"setup-mix-2x.png",192);
        u.play = true;
        u.snapshot.active = 2;
        u.snapshot.reference = L"desk";
        u.snapshot.input = {Phase::Playing,.23f};
        for (auto& r : u.settings.routes) u.snapshot.outputs[r.id] = {Phase::Playing,.17f,64,10,10000,48000};
        render(L"setup-playing-2x.png",192);
        u.changePage(Page::Timing);
        render(L"setup-timing-2x.png",192);
        u = {};
        std::cout << "PASS Setup screens, empty, selected, disconnected, conflicting, 365 DIP and long lists\n";
        u.settings.routes = {{L"desk",68,128},{L"wireless",52,0},{L"studio",35,46,true}};
        u.settings.master = 72;
        u.settings.source = L"cable";
        u.settings.reference = L"desk";
        u.settings.microphone = L"mic";
        u.snapshot.devices = {{L"cable",L"CABLE Output (VB-Audio Virtual Cable)",false,true},
                              {L"mic",L"USB room microphone",false,true},
                              {L"desk",L"Desk monitors",true,true,true,Icon::Pair},
                              {L"wireless",L"Living room",true,true,false,Icon::Portable},
                              {L"studio",L"Studio headphones",true,true,false,Icon::Headphones}};
        u.snapshot.active = 3;
        u.snapshot.reference = L"desk";
        u.snapshot.input = {Phase::Playing,.23f};
        for (const auto& r : u.settings.routes)
            u.snapshot.outputs[r.id] = {Phase::Playing,r.muted ? 0.f : r.gain * .0024f,64+r.delayMs,10,
                                        10000,48000,-32,0,0};
        u.play = true;
        u.videoEstimate = 202;
        for (int i = 0; i < int(u.history.size()); ++i)
            u.history[i] = float(.002 + .7*std::pow(.5 + .45*std::cos(i*.11) + .05*std::sin(i*1.3),4));
        render(L"mix.png");
        for (int i = 0; i < 3; ++i) for (auto a : {Action::Gain,Action::Delay,Action::Mute,Action::More})
            if (!u.control({a,i})) throw std::runtime_error("Missing standard mixer control");
        u.changePage(Page::Timing);
        u.tick = true;
        u.snapshot.beat = 2;
        u.snapshot.measurements = {{L"desk",12},{L"wireless",140}};
        u.snapshot.confidence = {{L"desk",87},{L"wireless",71}};
        render(L"timing.png");
        if (u.maxScroll) throw std::runtime_error("Two room check results should fit on the timing page");
        u.tick = false;
        u.sync = SyncMode::Align;
        u.snapshot.liveResults = true;
        u.settings.routes[0].delayMs = 103;
        u.snapshot.liveTrims = {{L"desk",25},{L"wireless",0}};
        u.snapshot.message = L"Aligned for this session. Saved delays unchanged.";
        render(L"live.png");
        if (!u.control({Action::EndSync})) throw std::runtime_error("Live microphone stop is missing");
        u.sync = SyncMode::Off;
        u.settings.routes[0].delayMs = 128;
        u.snapshot.liveTrims.clear();
        u.snapshot.liveResults = false;
        u.snapshot.message.clear();
        u.changePage(Page::Video);
        u.settings.videoTrim = 15;
        auto pictureControl = [&](Key key) -> const Control& {
            auto control = u.control(key);
            if (!control) throw std::runtime_error("Missing picture control");
            return *control;
        };
        render(L"picture.png");
        if (!pictureControl({Action::ViewerMode,0}).pressed || pictureControl({Action::ViewerMode,1}).pressed)
            throw std::runtime_error("The player overlay should be selected by default");
        u.videoOpen = true;
        auto checkPictureStatus = [&] {
            winrt::com_ptr<Accessible> tree;
            tree.attach(new Accessible(nullptr,u,{}));
            VARIANT item{};
            item.vt = VT_I4;
            item.lVal = long(&pictureControl({Action::ViewerMode,0}) - u.controls.data()) + 1;
            BSTR description{};
            winrt::check_hresult(tree->get_accDescription(item,&description));
            bool matches = description && u.videoStatus == description;
            SysFreeString(description);
            if (!matches) throw std::runtime_error("Screen reader is missing the picture resolution");
        };
        u.videoStatus = L"Native 2560 × 1440    ·    Up to 60 fps";
        render(L"picture-active.png");
        checkPictureStatus();
        if (u.control({Action::Fullscreen}) || !u.control({Action::StopView}) ||
            pictureControl({Action::ShowView}).name != L"Show player")
            throw std::runtime_error("The player owns full screen in overlay mode");
        u.videoStatus = L"Scaled to 1856 × 1044    ·    Up to 24 fps";
        render(L"picture-scaled.png",144);
        checkPictureStatus();
        u.overPlayer = false;
        u.videoStatus = L"Viewing at 217 ms";
        render(L"picture-separate.png");
        if (!pictureControl({Action::ViewerMode,1}).pressed || !u.control({Action::Fullscreen}) ||
            pictureControl({Action::ShowView}).name != L"Show viewer")
            throw std::runtime_error("Separate viewer controls missing");
        u.overPlayer = true;
        u.videoOpen = false;
        u.videoStatus.clear();
        u.changePage(Page::Activity);
        render(L"activity.png");
        if (u.maxScroll) throw std::runtime_error("Three speakers should fit on the health page");
        u.changePage(Page::Mix);
        u.settings.labels[L"wireless"].alias = L"Living room loudspeakers with an exceptionally long title";
        u.snapshot.outputs[L"wireless"].phase = Phase::Missing;
        u.snapshot.active = 2;
        u.settings.routes[1].delayMs = 2000;
        u.settings.routes[1].gain = 100;
        u.settings.routes[0].solo = true;
        u.settings.routes[0].muted = true;
        u.focus = {Action::Source};
        u.height = 445;
        render(L"compact.png",144);
        u.scroll = 4000;
        u.focus = {};
        u.notice = L"An output disconnected. Other speakers are still playing.";
        render(L"scrolled.png");
        if (!u.control({Action::Gain,2})) throw std::runtime_error("Final row is unreachable");
        u.notice.clear();
        u.height = panelHeight;
        u.scroll = 0;
        u.settings.routes[0].solo = false;
        u.settings.routes[0].muted = false;
        u.settings.labels[L"wireless"].alias = L"Living room";
        u.snapshot.input.phase = Phase::Waiting;
        u.snapshot.input.peak = 0;
        u.settings.routes[1].delayMs = 40;
        u.saveError = L"Could not save settings.json. Check the folder and free space.";
        render(L"offline.png",192);
        if (!u.control({Action::Notices})) throw std::runtime_error("Save error is unreachable");
        std::cout << "PASS Direct2D widget, all pages, 100/150/200% scaling, keyboard focus, scrolling and hit targets\n";
        return 0;
    } catch (const winrt::hresult_error& e) {
        std::wcerr << e.message().c_str() << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
