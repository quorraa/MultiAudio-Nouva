#include "widget.hpp"
#include "surface.hpp"
#include "accessibility.hpp"
#include "audio.hpp"
#include "viewer.hpp"
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <cwctype>
#include <set>

namespace nouva {
namespace {
using namespace ui;
using std::to_wstring;
constexpr UINT trayMessage = WM_APP + 1, showWidget = WM_APP + 2, quitWidget = WM_APP + 3;
constexpr UINT commitEditor = WM_APP + 4, deferHide = WM_APP + 5;
constexpr UINT accessibleAction = WM_APP + 6, showSetup = WM_APP + 7;
constexpr UINT tickTimer = 10, saveTimer = 11, repeatTimer = 12;
constexpr UINT iconId = 1;
constexpr int nextCommand = 10;
constexpr wchar_t appName[] = L"MultiAudio Nouva";

wstring keyFor(const fs::path& path) {
    // One notification icon and writer per config, including disposable test profiles.
    uint64_t key = 14695981039346656037ull;
    const auto canonical = fs::absolute(path).lexically_normal();
    for (wchar_t c : canonical.native())
        key = (key ^ uint64_t(towlower(c))) * 1099511628211ull;
    return L"Nouva.Native." + to_wstring(key);
}

wstring menuText(const wstring& name) {
    wstring out;
    for (auto c : name) { if (c == L'&') out += c; out += c; }
    return out;
}

struct Menu {
    HMENU handle = CreatePopupMenu();
    ~Menu() { DestroyMenu(handle); }
    void item(int command, const wstring& text, bool enabled = true, bool checked = false) {
        AppendMenuW(handle, MF_STRING | (enabled ? MF_ENABLED : MF_GRAYED) |
                    (checked ? MF_CHECKED : MF_UNCHECKED), command, menuText(text).c_str());
    }
    void line() { AppendMenuW(handle, MF_SEPARATOR, 0, nullptr); }
    void heading(const wstring& text) { item(0, text, false); }
};

struct ScopeFlag {
    bool& flag;
    bool previous;
    explicit ScopeFlag(bool& value) : flag(value), previous(value) { flag = true; }
    ~ScopeFlag() { flag = previous; }
};

enum class EditMode { None, Alias, Number };

class Widget {
    Options options;
    wstring windowClass;
    HWND hwnd{}, editor{}, tooltip{};
    HFONT editorFont{};
    wstring tooltipText;
    HICON trayIcon{};
    NOTIFYICONDATAW tray{sizeof(NOTIFYICONDATAW)};
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool inMenu = false, dirty = false, writable = true, quitting = false;
    bool tracking = false, noticePending = false;
    bool trayAdded = false, positioning = false;
    int monitorDpi = 96;
    float scale = 1;
    Time noticeExpires{}, lastHistory{}, lastDraw{}, lastTray{};
    POINT lastCursor{};
    Key drag{}, pressed{}, editing{};
    EditMode editMode = EditMode::None;
    Id editId;
    Audio audio;
    Viewer viewer;
    Ui state;
    winrt::com_ptr<Accessible> accessibility;
    Surface surface;
    int lastMeasurement = 0;
    int ignoreThrough = 0;
    int lastRevision = -1;
    uint64_t lastActivity = 0;
    Time nextLogWrite = 0;
    bool logWarning = false;
    wstring lastTip;
    bool scrolling = false;
    float scrollAnchor = 0;
    int scrollStart = 0;

    void repaint() { if (hwnd && IsWindowVisible(hwnd)) InvalidateRect(hwnd,nullptr,FALSE); }

    void notify(wstring info, int duration = 4200) {
        state.notice = std::move(info);
        noticeExpires = clockNow() + Time(duration)*ms;
        noticePending = true;
        repaint();
    }

    void apply(bool save = true) {
        auto& s = state.settings;
        if (s.routes.empty() || !state.canStart()) state.play = false;
        if (!state.play) {
            state.tick = false;
            if (state.sync != SyncMode::Off) discardReadings();
            state.sync = SyncMode::Off;
        }
        audio.update(s,state.play,state.dim,state.tick,state.sync,state.markerPercent);
        if (save && writable) {
            dirty = true;
            SetTimer(hwnd,saveTimer,350,nullptr);
        }
        repaint();
    }

    void saveNow() {
        KillTimer(hwnd,saveTimer);
        if (dirty && writable) {
            dirty = !saveSettings(options.settings,state.settings,state.saveError);
            repaint();
        }
    }

    void showInfo(const wstring& message) {
        ScopeFlag active(inMenu);
        MessageBoxW(hwnd,message.c_str(),appName,MB_OK | MB_ICONINFORMATION);
    }

    void stop() {
        if (state.measuring) audio.cancelMeasurement();
        state.play = false;
        state.tick = false;
        apply(false);
    }

    void transport() {
        if (state.setup.active) return;
        if (state.play || state.measuring) stop();
        else if (state.canStart() && !state.measuring) { state.play = true; apply(false); }
        else notify(L"Choose a source and add a speaker first.");
    }

    void addTray() {
        tray.hWnd = hwnd;
        tray.uID = iconId;
        tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        tray.uCallbackMessage = trayMessage;
        tray.hIcon = trayIcon;
        wcscpy_s(tray.szTip,appName);
        trayAdded = Shell_NotifyIconW(NIM_ADD,&tray) != FALSE;
        if (trayAdded) {
            tray.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION,&tray);
            lastTip.clear();
        }
    }

    void trayStatus() {
        if (!trayAdded) { addTray(); return; }
        auto tip = L"Nouva  /  " + state.stateText() + L"  /  " + to_wstring(state.settings.master) + L"%";
        if (tip == lastTip) return;
        lastTip = tip;
        wcsncpy_s(tray.szTip,tip.c_str(),_TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY,&tray);
    }

    void position(HMONITOR target = nullptr) {
        if (positioning) return;
        ScopeFlag moving(positioning);
        NOTIFYICONIDENTIFIER ident{sizeof ident};
        ident.hWnd = hwnd;
        ident.uID = iconId;
        RECT icon{};
        bool located = SUCCEEDED(Shell_NotifyIconGetRect(&ident,&icon));
        POINT anchor{icon.right,icon.bottom};
        if (!located) GetCursorPos(&anchor);
        MONITORINFO mi{sizeof mi};
        if (state.setup.active && !target) {
            if (IsWindowVisible(hwnd)) target = MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
            else GetCursorPos(&anchor);
        }
        auto monitor = target ? target : MonitorFromPoint(anchor,MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(monitor,&mi);
        auto desk = mi.rcWork;
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&dx,&dy);
        monitorDpi = int(dx);
        if (state.setup.active) {
            int w = desk.right-desk.left, h = desk.bottom-desk.top;
            auto size = fitSetup(w,h,monitorDpi);
            state.wide = size.wide;
            scale = float(size.width)/state.width();
            state.height = size.height/scale;
            SetWindowPos(hwnd,HWND_NOTOPMOST,desk.left+(w-size.width)/2,desk.top+(h-size.height)/2,
                         size.width,size.height,SWP_NOACTIVATE | SWP_FRAMECHANGED);
            return;
        }
        state.wide = false;
        const auto margin = std::max(4,MulDiv(10,monitorDpi,96));
        int width = std::min(int(desk.right-desk.left)-2*margin,MulDiv(panelWidth,monitorDpi,96));
        width = std::min(width, int((desk.bottom-desk.top-2*margin)*panelWidth/365));
        width = std::max(1,width);
        scale = float(width)/panelWidth;
        int height = std::min(int(desk.bottom-desk.top)-2*margin,int(std::round(panelHeight*scale)));
        bool leftSide = located && icon.right <= desk.left + 8;
        bool upper = located && icon.bottom <= desk.top + 8;
        int x = leftSide ? desk.left + margin : desk.right - margin - width;
        int y = upper ? desk.top + margin : desk.bottom - margin - height;
        if (located && !leftSide && icon.left < desk.right && icon.left > desk.left)
            x = std::clamp(int(icon.right - width/2),int(desk.left+margin),int(desk.right-margin-width));
        SetWindowPos(hwnd,HWND_TOPMOST,x,y,width,height,SWP_NOACTIVATE | SWP_FRAMECHANGED);
        state.height = height/scale;
    }

    void changeShell() {
        // Setup participates in Alt+Tab so the Windows volume mixer can sit
        // in front of it. Return to the compact, topmost tool window on exit.
        ScopeFlag changing(inMenu);
        bool visible = IsWindowVisible(hwnd);
        auto monitor = visible && state.setup.active ? MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST) : nullptr;
        if (visible) ShowWindow(hwnd,SW_HIDE);
        auto style = GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        style &= ~(WS_EX_APPWINDOW | WS_EX_TOOLWINDOW);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style | (state.setup.active ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW));
        surface.reset();
        if (visible) {
            position(monitor);
            ShowWindow(hwnd,SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        repaint();
    }

    void show() {
        if (IsWindowVisible(hwnd)) {
            SetForegroundWindow(hwnd);
            repaint();
            return;
        }
        position();
        ShowWindow(hwnd,SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        repaint();
    }

    void hide() {
        if (!trayAdded) {
            notify(L"Tray unavailable. Use the menu to exit.");
            return;
        }
        finishEdit(true);
        saveNow();
        if (GetCapture() == hwnd) ReleaseCapture();
        state.focus = state.hover = {};
        ShowWindow(hwnd,SW_HIDE);
    }

    POINT anchorFor(Key key) const {
        POINT point{};
        if (const auto* c = state.control(key)) {
            point.x = LONG((c->rect.x+c->rect.w)*scale);
            point.y = LONG((c->rect.y+c->rect.h)*scale);
            ClientToScreen(hwnd,&point);
        } else GetCursorPos(&point);
        return point;
    }

    int popup(Menu& menu, POINT where) {
        ScopeFlag active(inMenu);
        SetForegroundWindow(hwnd);
        int choice = TrackPopupMenu(menu.handle, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN,
                                    where.x,where.y,0,hwnd,nullptr);
        PostMessageW(hwnd,WM_NULL,0,0);
        return choice;
    }

    void stopViewer() {
        viewer.stop();
        state.videoStatus.clear();
        state.videoOpen = false;
    }

    void trayMenu(POINT point) {
        Menu menu;
        bool editingSetup = state.setup.active;
        menu.item(1,L"Open Nouva");
        menu.item(2,state.measuring ? L"Stop measurement and playback" : state.play ? L"Stop playback" : L"Play",
                  !editingSetup && (state.play || state.measuring || state.canStart()));
        menu.item(3,L"Dim  -20 dB",!editingSetup,state.dim);
        menu.line();
        menu.item(10,L"Setup guide");
        menu.item(4,L"Picture and video sync",!editingSetup);
        if (viewer.open()) menu.item(11,L"Stop viewer");
        if (state.sync != SyncMode::Off) menu.item(9,L"Stop room monitoring");
        menu.item(5,L"Refresh devices");
        menu.item(6,L"Keep widget open",!editingSetup,state.settings.pin);
        menu.item(7,L"Keyboard shortcuts");
        menu.line();
        menu.item(8,L"Quit Nouva");
        switch (popup(menu,point)) {
            case 1: show(); break;
            case 2: transport(); break;
            case 3: state.dim = !state.dim; apply(false); break;
            case 4: state.changePage(Page::Video); show(); break;
            case 5: audio.refresh(); break;
            case 6: state.settings.pin = !state.settings.pin; apply(); break;
            case 7: help(); break;
            case 8: PostMessageW(hwnd,quitWidget,0,0); break;
            case 9: stopSync(); break;
            case 10: beginSetup(); show(); break;
            case 11: stopViewer(); repaint(); break;
        }
    }

    void help() {
        showInfo(L"Ctrl + G   Setup guide\nSpace   Play or stop\nD   Dim or restore\nCtrl + 1 / 2 / 3 / 4   Switch tabs\n"
            L"Tab / Shift + Tab   Move between controls\nArrows   Adjust a focused control\n"
            L"Shift + click   Change delay by 10 ms\nPage Up / Page Down   Scroll\n"
            L"Enter   Confirm an edit\nEsc   Cancel, go back or hide\n\n"
            L"Over player keeps mouse and keyboard controls in the player. Open Picture from the tray to adjust delay.\n\n"
            L"In a separate viewer, use Left / Right for 10 ms or Ctrl for 1 ms. "
            L"F11 toggles full screen. Shift + right-click reopens Nouva.");
    }

    void discardReadings() {
        state.snapshot.measurements.clear();
        state.snapshot.confidence.clear();
        state.snapshot.message.clear();
        ignoreThrough = std::max(ignoreThrough,state.snapshot.measurementRevision);
    }

    void setupPage(GuideStep next) {
        state.setup.step = next;
        state.scroll = 0;
        state.focus = pressed = drag = {};
        setHover({});
        state.controls.clear();
        NotifyWinEvent(EVENT_OBJECT_REORDER,hwnd,OBJID_CLIENT,CHILDID_SELF);
        repaint();
    }

    void beginSetup() {
        if (state.setup.active) return;
        if (!writable) { showInfo(state.saveError + L"\n\n" + options.settings.wstring()); return; }
        if (state.play || state.measuring || state.snapshot.checking) {
            notify(L"Stop playback and room checks, then open Setup guide.");
            return;
        }
        finishEdit(true);
        state.setup.begin(state.settings,state.snapshot.devices);
        setupPage(GuideStep::Source);
        changeShell();
    }

    void exitSetup(bool commit) {
        auto& g = state.setup;
        if (!g.active || (commit && !g.ready(state.snapshot.devices))) return;
        auto next = commit ? g.result(state.snapshot.devices) : state.settings;
        next.setupPending = false;
        if (commit || state.settings.setupPending || dirty) {
            KillTimer(hwnd,saveTimer);
            if (!saveSettings(options.settings,next,state.saveError)) {
                // Keep the draft available to retry. Skip must always let a listener out.
                if (commit) { repaint(); return; }
                dirty = true;
            } else dirty = false;
        }
        audio.testSpeaker(next,{},state.dim);
        if (commit && (state.settings.routes != next.routes || state.settings.source != next.source ||
                       state.settings.input != next.input)) discardReadings();
        state.settings = std::move(next);
        g = {};
        state.controls.clear();
        state.changePage(Page::Mix);
        changeShell();
        apply(false);
        if (!commit) notify(L"Reopen Setup guide from the tray or press Ctrl + G.");
        else state.notice.clear();
        NotifyWinEvent(EVENT_OBJECT_REORDER,hwnd,OBJID_CLIENT,CHILDID_SELF);
    }

    void setupSource(Key key) {
        auto& g = state.setup;
        auto devices = state.snapshot.devices;
        Menu menu;
        bool found = false;
        for (int i=0; i<int(devices.size()); ++i) {
            const auto& d = devices[i];
            if (!Setup::matches(d,g.mode)) continue;
            menu.item(nextCommand+i,d.name+(d.preferred ? L"  (default)" : L""),true,d.id == g.draft.source);
            found = true;
        }
        if (!found) menu.heading(L"No connected devices");
        menu.line();
        menu.item(1,L"Refresh devices");
        int choice = popup(menu,anchorFor(key));
        if (choice == 1) audio.refresh();
        if (choice >= nextCommand && g.active) {
            g.automatic = false;
            g.select(g.mode,state.snapshot.devices,devices.at(choice-nextCommand).id);
        }
    }

    void setupAction(Key key) {
        auto& g = state.setup;
        auto& devices = state.snapshot.devices;
        switch (key.action) {
            case Action::SetupMode:
                g.automatic = false;
                g.select(SourceMode(key.arg),devices);
                break;
            case Action::SetupSource: setupSource(key); break;
            case Action::SetupSpeaker: case Action::SetupTest: {
                if (size_t(key.arg) >= g.outputIds.size()) return;
                const auto& id = g.outputIds[key.arg];
                if (key.action == Action::SetupSpeaker) {
                    audio.testSpeaker(state.settings,{},state.dim);
                    if (!g.toggle(id,devices,state.settings)) notify(L"Device unavailable or speaker limit reached.");
                } else if (g.canTest(id,devices)) {
                    audio.testSpeaker(g.draft,id,state.dim);
                    notify(L"Test requested. No sound? Check Windows volume.",2600);
                }
                break;
            }
            case Action::SetupNext:
                if (!g.sourceReady(devices)) return;
                if (g.step == GuideStep::Source) setupPage(GuideStep::Speakers);
                else if (g.ready(devices)) {
                    if (g.step == GuideStep::Speakers) {
                        audio.testSpeaker(state.settings,{},state.dim);
                        state.notice.clear();
                        setupPage(GuideStep::Review);
                    } else exitSetup(true);
                }
                break;
            case Action::SetupBack:
                audio.testSpeaker(state.settings,{},state.dim);
                setupPage(g.step == GuideStep::Review ? GuideStep::Speakers : GuideStep::Source);
                break;
            case Action::SetupSkip: exitSetup(false); break;
            case Action::MixerSettings: case Action::CableSite: case Action::SoundSettings: {
                auto url = key.action == Action::CableSite ? L"https://vb-audio.com/Cable/" :
                           key.action == Action::MixerSettings ? L"ms-settings:apps-volume" : L"ms-settings:sound";
                if (INT_PTR(ShellExecuteW(hwnd,L"open",url,nullptr,nullptr,SW_SHOWNORMAL)) <= 32)
                    notify(key.action == Action::CableSite ? L"Visit vb-audio.com/Cable/ in your browser." :
                           L"Open Windows Settings > System > Sound.");
                break;
            }
            default: return;
        }
        repaint();
    }

    void chooseSource(bool mic, Key key) {
        auto& s = state.settings;
        auto devices = state.snapshot.devices;
        Menu menu;
        for (bool render : {false,true}) {
            if (render && mic) break;
            if (render) menu.line();
            menu.heading(render ? L"Loopback  /  original device also plays" :
                         mic ? L"Room microphone" : L"Capture inputs");
            bool found = false;
            for (size_t i = 0; i < devices.size(); ++i) {
                const auto& d = devices[i];
                if (d.output != render || !d.active) continue;
                bool used = render && routeById(s.routes,d.id) != s.routes.end();
                if (!render && !mic) {
                    for (const auto& r : s.routes)
                        if (auto* out = findDevice(devices,r.id); out && cablePair(d.name,out->name)) used = true;
                }
                bool selected = mic ? d.id == s.microphone :
                    s.input != Input::Tone && d.id == s.source;
                menu.item(nextCommand + int(i),d.name + (used ? L"  (output)" : d.preferred ? L"  (default)" : L""),
                          !used,selected);
                found = true;
            }
            if (!found) menu.heading(L"No connected devices");
        }
        menu.line();
        if (!mic) menu.item(1,L"440 Hz test tone",true,s.input == Input::Tone);
        else menu.item(2,L"Clear microphone",true,s.microphone.empty());
        menu.item(3,L"Refresh devices");
        auto choice = popup(menu,anchorFor(key));
        if (!choice) return;
        if (choice == 3) { audio.refresh(); return; }
        if (choice == 1) { s.input = Input::Tone; s.source.clear(); }
        else if (choice == 2) { s.microphone.clear(); discardReadings(); }
        else {
            auto& d = devices.at(choice-nextCommand);
            if (mic) { s.microphone = d.id; discardReadings(); }
            else {
                if (d.output && routeById(s.routes,d.id) != s.routes.end()) return;
                s.source = d.id;
                s.input = d.output ? Input::Loopback : Input::Capture;
            }
            s.labels[d.id].lastName = d.name;
        }
        apply();
    }

    void chooseOutput(Key key) {
        auto& s = state.settings;
        auto devices = state.snapshot.devices;
        bool add = key.action == Action::Add;
        Menu menu;
        menu.heading(add ? L"Add playback device" : L"Change playback device");
        bool found = false;
        for (size_t i = 0; i < devices.size(); ++i) {
            const auto& d = devices[i];
            if (!d.output || !d.active) continue;
            bool current = !add && d.id == s.routes.at(key.arg).id;
            bool feedback = isFeedback(s,d.id,devices);
            bool valid = !feedback && assignable(s,d.id);
            wstring suffix = current ? L"" : feedback ? L"  (source)" : !valid ? L"  (in use)" :
                             d.preferred ? L"  (default)" : L"";
            menu.item(nextCommand + int(i),labelOf(s,devices,d.id)+suffix,valid || current,current);
            found = true;
        }
        if (!found) menu.heading(L"No connected devices");
        menu.line();
        menu.item(1,L"Refresh devices");
        auto choice = popup(menu,anchorFor(key));
        if (!choice) return;
        if (choice == 1) { audio.refresh(); return; }
        auto& d = devices.at(choice-nextCommand);
        if (!assignable(s,d.id) || isFeedback(s,d.id,devices)) return;
        if (add) {
            if (s.routes.size() >= maxRoutes) return;
            s.routes.push_back({d.id});
            if (s.routes.size() > 3) state.scroll = 10000;
        } else {
            auto& r = s.routes.at(key.arg);
            if (r.id == s.reference) s.reference = d.id;
            r.id = d.id;
            r.measuredMs = -1;
        }
        s.labels[d.id].lastName = d.name;
        normalize(s);
        discardReadings();
        apply();
    }


    void routeMenu(Key key) {
        auto& s = state.settings;
        auto& r = s.routes.at(key.arg);
        auto anchor = anchorFor(key);
        Menu menu;
        menu.heading(labelOf(s,state.snapshot.devices,r.id));
        menu.item(1,L"Rename...");
        menu.item(2,L"Speaker icon...");
        auto* device = findDevice(state.snapshot.devices,r.id);
        bool audible = device && device->active && routeGain(s,r,state.dim)>0 &&
                       !isFeedback(s,r.id,state.snapshot.devices);
        menu.item(3,L"Play identification tone",audible && !state.measuring && !state.snapshot.checking);
        menu.item(4,L"Timing reference",!state.measuring,r.id == s.reference);
        menu.item(5,L"Reset delay",r.delayMs != 0 && !state.measuring);
        if (r.measuredMs >= 0) menu.item(7,L"Clear room estimate ("+to_wstring(r.measuredMs)+L" ms)",!state.measuring);
        menu.line();
        menu.item(6,L"Remove output",!state.measuring);
        switch (popup(menu,anchor)) {
            case 1:
                beginEdit({Action::Route,key.arg},EditMode::Alias);
                return;
            case 2: {
                Menu icons;
                int n = 0;
                for (auto name : {L"Automatic",L"Speaker",L"Bookshelf pair",L"Soundbar",
                                  L"Portable speaker",L"Headphones"}) {
                    icons.item(10+n,name,true,int(s.labels[r.id].kind) == n);
                    ++n;
                }
                auto choice = popup(icons,anchor);
                if (!choice) return;
                s.labels[r.id].kind = Icon(choice-10);
                break;
            }
            case 3: audio.ping(r.id); return;
            case 4: s.reference = r.id; break;
            case 5: r.delayMs = 0; break;
            case 6:
                s.routes.erase(s.routes.begin()+key.arg);
                state.focus = state.hover = {};
                normalize(s);
                discardReadings();
                break;
            case 7: r.measuredMs = -1; discardReadings(); break;
            default: return;
        }
        apply();
    }

    static LRESULT CALLBACK editProc(HWND edit, UINT message, WPARAM w, LPARAM l,
                                     UINT_PTR, DWORD_PTR userdata) {
        auto* app = reinterpret_cast<Widget*>(userdata);
        if (message == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) {
            PostMessageW(app->hwnd,commitEditor,w != VK_ESCAPE,LPARAM(edit));
            return 0;
        }
        if (message == WM_KILLFOCUS)
            PostMessageW(app->hwnd,commitEditor,TRUE,LPARAM(edit));
        if (message == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;
        return DefSubclassProc(edit,message,w,l);
    }

    void beginEdit(Key key, EditMode mode) {
        const auto* c = state.control(key);
        if (!c) return;
        finishEdit(true);
        auto& s = state.settings;
        Rect r = c->rect;
        editing = key;
        editMode = mode;
        editId.clear();
        wstring value;
        if (mode == EditMode::Alias) {
            editId = s.routes.at(key.arg).id;
            value = s.labels[editId].alias;
            r.w = 380;
            r.x = 18;
        } else {
            value = to_wstring(c->value);
            if (key.action == Action::GainNumber || key.action == Action::Delay) editId = s.routes.at(key.arg).id;
            float center = r.cx();
            r.w = std::max(r.w,65.f);
            r.x = center - r.w*.5f;
        }
        r.h = 29;
        editor = CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",value.c_str(),
                       WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | (mode == EditMode::Number ? ES_NUMBER | ES_CENTER : 0),
                       int(r.x*scale),int(r.y*scale),int(r.w*scale),int(r.h*scale),
                       hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!editor) { editMode = EditMode::None; notify(L"Could not open the editor."); return; }
        editorFont = CreateFontW(-int(std::round(15*scale)),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                                DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        SendMessageW(editor,WM_SETFONT,WPARAM(editorFont),TRUE);
        SendMessageW(editor,EM_SETLIMITTEXT,mode == EditMode::Alias ? 80 : 4,0);
        if (mode == EditMode::Alias)
            SendMessageW(editor,EM_SETCUEBANNER,TRUE,LPARAM(L"Display name. Clear to use Windows name."));
        SetWindowSubclass(editor,editProc,1,DWORD_PTR(this));
        SetFocus(editor);
        SendMessageW(editor,EM_SETSEL,0,-1);
    }

    void finishEdit(bool commit) {
        if (!editor) return;
        wchar_t buffer[100]{};
        GetWindowTextW(editor,buffer,int(std::size(buffer)));
        HWND edit = std::exchange(editor,nullptr);
        RemoveWindowSubclass(edit,editProc,1);
        DestroyWindow(edit);
        DeleteObject(std::exchange(editorFont,nullptr));
        auto mode = std::exchange(editMode,EditMode::None);
        if (GetForegroundWindow() == hwnd) SetFocus(hwnd);
        if (!commit) { repaint(); return; }
        auto& s = state.settings;
        if (mode == EditMode::Alias) {
            wstring name(buffer);
            auto start = name.find_first_not_of(L" \t");
            s.labels[editId].alias = start == wstring::npos ? L"" :
                name.substr(start,name.find_last_not_of(L" \t")-start+1);
            apply();
        } else if (*buffer) {
            wchar_t* end = nullptr;
            auto value = std::wcstol(buffer,&end,10);
            if (!end || *end) { notify(L"Enter a whole number."); return; }
            setNumber(editing,int(value));
        }
        repaint();
    }

    void videoValue(int value) {
        auto& s = state.settings;
        value = std::clamp(value,0,maxVideoMs);
        if (s.videoAuto) s.videoTrim = value - state.videoEstimate;
        else s.videoManual = value;
        viewer.setDelay(value);
        apply();
    }

    void setNumber(Key key, int value) {
        auto& s = state.settings;
        switch (key.action) {
            case Action::Master: case Action::MasterNumber:
                s.master = std::clamp(value,0,100); break;
            case Action::Gain: case Action::GainNumber:
                s.routes.at(key.arg).gain = std::clamp(value,0,100); break;
            case Action::Delay:
                s.routes.at(key.arg).delayMs = std::clamp(value,0,maxDelayMs); break;
            case Action::VideoTime: case Action::VideoNumber: videoValue(value); return;
            default: return;
        }
        apply();
        if (auto* control = state.control(key))
            NotifyWinEvent(EVENT_OBJECT_VALUECHANGE,hwnd,OBJID_CLIENT,long(control - state.controls.data())+1);
    }

    void adjustTime(int amount) {
        videoValue(videoDelay(state.settings,state.videoEstimate)+amount);
    }

    void stopSync() {
        state.sync = SyncMode::Off;
        discardReadings();
        apply(false);
    }

    void liveSync(Key key) {
        auto& s = state.settings;
        auto mic = findDevice(state.snapshot.devices,s.microphone);
        bool ready = state.play && mic && mic->active && !mic->output;
        Menu menu;
        menu.heading(ready ? L"Live room sync" : L"Choose a mic and start playback first");
        menu.item(1,L"Off",true,state.sync == SyncMode::Off);
        menu.item(2,L"Monitor only",ready,state.sync == SyncMode::Monitor);
        menu.item(3,L"Auto-align for this session",ready,state.sync == SyncMode::Align);
        menu.line();
        menu.heading(L"Probe level before master and speaker volume");
        for (int n : {1,2,3,4,5}) menu.item(10+n,to_wstring(n)+L"%",true,n == state.markerPercent);
        auto choice = popup(menu,anchorFor(key));
        if (!choice) return;
        if (choice == 1) { stopSync(); return; }
        if (choice > 10) {
            state.markerPercent = choice-10;
            apply(false);
            notify(L"Live probe level set to "+to_wstring(state.markerPercent)+L"%.");
            return;
        }
        if (!ready) return;
        ScopeFlag active(inMenu);
        auto prompt = L"Listen with "+labelOf(s,state.snapshot.devices,s.microphone)+
                      L" during brief checks? Each check plays a quiet rising and falling sweep on each audible speaker, "
                      L"then waits one minute. Music keeps playing. No recording is saved.\n\n"+
                      (choice == 3 ? L"Automatic alignment adds temporary delays for complete matches. "
                                   : L"Monitoring shows the results without changing delays. ")+
                      L"Stop live sync or playback to end microphone checks.";
        if (MessageBoxW(hwnd,prompt.c_str(),L"Enable live room sync",
                        MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONINFORMATION) != IDOK) return;
        state.sync = choice == 2 ? SyncMode::Monitor : SyncMode::Align;
        state.tick = false;
        discardReadings();
        apply(false);
    }

    void beginMeasure() {
        ScopeFlag active(inMenu);
        auto prompt = L"Play a rising and falling sweep through each audible speaker and listen with " +
                      labelOf(state.settings,state.snapshot.devices,state.settings.microphone) +
                      L"? Place it where you listen. Music fades out during the check. "
                      L"No recording is saved.\n\nUse a comfortable speaker volume before continuing.";
        if (MessageBoxW(hwnd,prompt.c_str(),L"Measure speaker timing",
                        MB_OKCANCEL | MB_DEFBUTTON2 | MB_ICONINFORMATION) != IDOK) return;
        state.tick = false;
        state.measuring = true;
        state.scroll = 0;
        discardReadings();
        apply(false);
        audio.measure();
    }

    void applyMeasurements() {
        const auto& matched = state.snapshot.measurements;
        if (matched.empty() || state.measuring || state.snapshot.liveResults) return;
        auto offsets = alignment(matched);
        auto& s = state.settings;
        for (auto& route : s.routes) if (matched.contains(route.id)) {
            if (matched.size() > 1) route.delayMs = offsets.at(route.id);
            route.measuredMs = matched.at(route.id);
        }
        apply();
        notify(matched.size() == 1 ? L"Saved the speaker estimate for picture sync." :
               L"Aligned measured speakers. Other delays are unchanged.");
    }

    void persistActivity(bool closed = false) {
        const auto& snap = state.snapshot;
        if (!closed && (clockNow() < nextLogWrite || (nextLogWrite && snap.activityRevision == lastActivity))) return;
        wstring contents = L"MultiAudio Nouva  " + to_wstring(GetCurrentProcessId()) + L"\r\n";
        for (const auto& event : snap.activity) contents += event + L"\r\n";
        if (closed) contents += timeText() + L"  Quit.\r\n";
        wstring error;
        auto file = options.settings;
        file += L".session.log";
        nextLogWrite = clockNow() + 3*sec;
        if (writeText(file,contents,error)) {
            lastActivity = snap.activityRevision;
            logWarning = false;
        } else if (!logWarning) { notify(error); logWarning = true; }
    }

    void exportLog() {
        wstring text;
        for (auto& event : state.snapshot.activity) text += event + L"\r\n";
        wstring error;
        auto path = options.settings.parent_path() / L"last-session.txt";
        if (writeText(path,text,error)) {
            ShellExecuteW(hwnd,L"open",path.parent_path().c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            notify(L"Exported last-session.txt to your settings folder.");
        } else notify(error);
    }

    void perform(Key key, bool largeStep = false) {
        auto c = state.control(key);
        if (!c || !c->enabled) return;
        if (state.setup.active && key.action != Action::Hide && key.action != Action::Rescan &&
            key.action != Action::Notices) { setupAction(key); return; }
        int index = key.arg;
        auto& s = state.settings;
        switch (key.action) {
            case Action::SetupOpen: beginSetup(); break;
            case Action::Pin: s.pin = !s.pin; apply(); break;
            case Action::Hide: hide(); break;
            case Action::Play: transport(); break;
            case Action::Dim: state.dim = !state.dim; apply(false); break;
            case Action::MasterNumber: case Action::GainNumber: case Action::Delay:
            case Action::VideoNumber: beginEdit(key,EditMode::Number); break;
            case Action::Source: chooseSource(false,key); break;
            case Action::Add: case Action::Route: chooseOutput(key); break;
            case Action::Reveal: scrollBy(95 + rowHeight*index - state.scroll); break;
            case Action::More: routeMenu(key); break;
            case Action::Mute: {
                auto& r = s.routes.at(index);
                r.muted = !r.muted;
                apply();
                break;
            }
            case Action::Solo: {
                auto& r = s.routes.at(index);
                r.solo = !r.solo;
                apply(false);
                break;
            }
            case Action::Less: case Action::MoreDelay: {
                int step = (key.action == Action::Less ? -1 : 1)*(largeStep ? 10 : 1);
                setNumber({Action::Delay,index},s.routes.at(index).delayMs+step);
                break;
            }
            case Action::Tab: state.changePage(Page(index)); break;
            case Action::Profile: s.profile = Profile(index); apply(); break;
            case Action::Tick: state.tick = !state.tick; apply(false); break;
            case Action::Mic: chooseSource(true,key); break;
            case Action::Measure: beginMeasure(); break;
            case Action::LiveSync: liveSync(key); break;
            case Action::EndSync: stopSync(); break;
            case Action::Cancel: audio.cancelMeasurement(); break;
            case Action::Apply: applyMeasurements(); break;
            case Action::VideoMode:
                if (index == 1 && s.videoAuto) s.videoManual = videoDelay(s,state.videoEstimate);
                s.videoAuto = index == 0;
                viewer.setDelay(videoDelay(s,state.videoEstimate));
                apply(); break;
            case Action::Trim: adjustTime(index); break;
            case Action::ResetTrim:
                s.videoTrim = 0;
                if (!s.videoAuto) s.videoManual = state.videoEstimate;
                viewer.setDelay(videoDelay(s,state.videoEstimate));
                apply(); break;
            case Action::ViewerMode:
                state.overPlayer = index == 0;
                viewer.setOverPlayer(state.overPlayer);
                state.videoOpen = viewer.open();
                state.videoStatus = viewer.status();
                break;
            case Action::Choose: {
                ScopeFlag active(inMenu);
                auto point = anchorFor(key);
                auto success = viewer.choose(hwnd,point,videoDelay(s,state.videoEstimate),state.overPlayer);
                if (success && !s.pin) hide();
                state.videoStatus = viewer.status();
                state.videoOpen = viewer.open();
                break;
            }
            case Action::StopView: stopViewer(); break;
            case Action::ShowView: viewer.show(); break;
            case Action::Fullscreen: viewer.show(); viewer.fullscreen(); break;
            case Action::Rescan: audio.refresh(); notify(L"Refreshing Windows devices."); break;
            case Action::Logs: case Action::Back:
                state.logs = !state.logs; state.scroll = 0; state.focus = state.hover = {}; break;
            case Action::Folder: {
                auto path = options.settings.parent_path();
                std::error_code error;
                fs::create_directories(path,error);
                if (error || INT_PTR(ShellExecuteW(hwnd,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL)) <= 32)
                    notify(L"Could not open the settings folder.");
                break;
            }
            case Action::Export: exportLog(); break;
            case Action::Notices:
                if (!state.saveError.empty()) {
                    if (state.setup.active && state.setup.step == GuideStep::Review) exitSetup(true);
                    else if (writable) saveNow();
                    else showInfo(L"Saving is disabled. Check the settings file, then restart Nouva.\n\n"+
                                  options.settings.wstring());
                } else state.notice.clear();
                break;
            default: break;
        }
        repaint();
    }


    void poll() {
        auto now = clockNow();
        bool visible = IsWindowVisible(hwnd);
        if (noticePending && now >= noticeExpires) {
            state.notice.clear(); noticePending = false; repaint();
        }
        auto snap = audio.snapshot();
        if (snap.revision != lastRevision) {
            lastRevision = snap.revision;
            if (state.setup.active) state.setup.refresh(snap.devices);
            auto& s = state.settings;
            bool changed = false;
            for (const auto& d : snap.devices) {
                if (d.id != s.source && d.id != s.microphone &&
                    routeById(s.routes,d.id) == s.routes.end()) continue;
                auto& stored = s.labels[d.id].lastName;
                if (stored != d.name) { stored = d.name; changed = true; }
            }
            if (changed && !state.setup.active) apply();
            repaint();
        }
        if (snap.measurementRevision != lastMeasurement) {
            lastMeasurement = snap.measurementRevision;
            state.measuring = false;
            repaint();
        }
        if (snap.measuring) state.measuring = true;
        if (!snap.measuring && !snap.checking && state.sync == SyncMode::Off &&
            (snap.liveResults || (snap.measurementRevision <= ignoreThrough && ignoreThrough > 0))) {
            snap.measurements.clear();
            snap.confidence.clear();
            snap.message.clear();
        }
        if (now - lastHistory >= 100*ms) {
            Time elapsed = (now-lastHistory) / (100*ms);
            lastHistory += elapsed * (100*ms);
            auto& head = state.historyCursor;
            auto count = std::min(state.history.size(),size_t(elapsed));
            for (size_t i = 0; i < count; ++i) {
                state.history[head] = state.play && (count <= 2 || i+1 == count) ? snap.input.peak : 0;
                head = (head+1) % state.history.size();
            }
        }
        if (snap.estimateMs > 0 && (snap.active || !state.play)) {
            int diff = snap.estimateMs - state.videoEstimate;
            if (std::abs(diff) >= 3 || !state.play || !state.videoOpen) {
                if (state.videoOpen && std::abs(diff) < 25) state.videoEstimate += diff/3;
                else state.videoEstimate = snap.estimateMs;
                viewer.setDelay(videoDelay(state.settings,state.videoEstimate));
            }
        }
        if (snap.input.phase != state.snapshot.input.phase || snap.activity.size() != state.snapshot.activity.size()
            || snap.outputs.size() != state.snapshot.outputs.size() || viewer.open() != state.videoOpen ||
            viewer.status() != state.videoStatus) repaint();
        state.videoOpen = viewer.open();
        state.videoStatus = viewer.status();
        state.snapshot = std::move(snap);
        persistActivity();
        if (now-lastTray >= 600*ms) { trayStatus(); lastTray = now; }
        if (visible && (state.play || state.measuring || state.page == Page::Activity || state.videoOpen)
            && now-lastDraw >= 30*ms) repaint();
        auto period = visible && (state.play || state.measuring) ? 33 :
                      !visible && !state.play && !state.measuring && !state.videoOpen ? 750 : 100;
        if (timerMs != period) {
            timerMs = period;
            SetTimer(hwnd,tickTimer,period,nullptr);
        }
    }
    int timerMs = 0;

    void setHover(Key key) {
        if (key == state.hover) return;
        state.hover = key;
        if (tooltip) {
            TOOLINFOW tip{sizeof tip};
            tip.hwnd = hwnd;
            tip.uId = 1;
            auto c = state.control(key);
            tooltipText = c ? c->name : L"";
            tip.lpszText = tooltipText.data();
            SendMessageW(tooltip,TTM_POP,0,0);
            SendMessageW(tooltip,TTM_UPDATETIPTEXTW,0,LPARAM(&tip));
        }
        repaint();
    }

    void initTooltip() {
        tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                      CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!tooltip) return;
        TOOLINFOW tip{sizeof tip};
        tip.hwnd = hwnd;
        tip.uId = 1;
        tip.uFlags = TTF_SUBCLASS;
        tip.rect = {0,0,10000,10000};
        tip.lpszText = tooltipText.data();
        SendMessageW(tooltip,TTM_ADDTOOLW,0,LPARAM(&tip));
        SendMessageW(tooltip,TTM_SETDELAYTIME,TTDT_INITIAL,650);
        SendMessageW(tooltip,TTM_SETMAXTIPWIDTH,0,350);
    }

    void scrollBy(int amount) {
        finishEdit(true);
        state.scroll = std::clamp(state.scroll+amount,0,state.maxScroll);
        setHover({});
        state.focus = {};
        repaint();
    }

    void keyboard(WPARAM w) {
        bool shift = GetKeyState(VK_SHIFT)<0, ctrl = GetKeyState(VK_CONTROL)<0;
        if (w == VK_ESCAPE) {
            if (state.setup.active) {
                setupAction({state.setup.step == GuideStep::Source ? Action::SetupSkip : Action::SetupBack});
            }
            else if (state.logs) { state.logs = false; state.scroll = 0; repaint(); }
            else if (state.page != Page::Mix) { state.changePage(Page::Mix); repaint(); }
            else hide();
            return;
        }
        if (w == VK_F1) { help(); return; }
        if (ctrl && w == 'G') { beginSetup(); return; }
        if (!state.setup.active && ctrl && w >= '1' && w <= '4') { state.changePage(Page(w-'1')); repaint(); return; }
        if (w == VK_PRIOR || w == VK_NEXT) {
            scrollBy((w == VK_PRIOR ? -1 : 1) * std::max(70,int(state.height)-state.topHeight()-state.bottomHeight()-40));
            return;
        }
        if (w == 'D' && !state.setup.active) { state.dim = !state.dim; apply(false); return; }
        if (w == VK_TAB) {
            auto& controls = state.controls;
            int n = int(controls.size());
            if (!n) return;
            auto c = state.control(state.focus);
            int i = c ? int(c - controls.data()) : (shift ? 0 : -1);
            for (int j = 0; j < n; ++j) {
                i = (i + (shift ? n-1 : 1)) % n;
                if (controls[i].enabled) {
                    state.focus = controls[i].key;
                    NotifyWinEvent(EVENT_OBJECT_FOCUS,hwnd,OBJID_CLIENT,i+1);
                    break;
                }
            }
            repaint();
            return;
        }
        auto c = state.control(state.focus);
        if (w == VK_SPACE && (!c || c->slider())) { transport(); return; }
        if (!c || !c->enabled) return;
        if (w == VK_RETURN || w == VK_SPACE) {
            if (c->slider()) {
                auto action = c->key.action == Action::Master ? Action::MasterNumber :
                              c->key.action == Action::Gain ? Action::GainNumber : Action::VideoNumber;
                beginEdit({action,c->key.arg},EditMode::Number);
            } else perform(c->key,shift);
        } else if (c->value >= 0) {
            int step = shift ? 10 : 1;
            if (w == VK_LEFT || w == VK_DOWN) setNumber(c->key,c->value-step);
            if (w == VK_RIGHT || w == VK_UP) setNumber(c->key,c->value+step);
            if (w == VK_HOME || w == VK_END) setNumber(c->key,w == VK_HOME ? 0 : c->maximum);
        }
    }

    void updateDrag(float x) {
        if (const auto* c = state.control(drag)) {
            auto& r = c->rect;
            float f = std::clamp((x-r.x-8)/(r.w-16),0.f,1.f);
            int value = int(std::lround(c->maximum*f));
            if (c->value != value) setNumber(drag,value);
        }
    }

    void pointer(UINT message, WPARAM w, LPARAM l) {
        lastCursor = {GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        float x = lastCursor.x/scale, y = lastCursor.y/scale;
        if (message == WM_MOUSEMOVE && !tracking) {
            TRACKMOUSEEVENT t{sizeof t,TME_LEAVE,hwnd,0};
            TrackMouseEvent(&t);
            tracking = true;
        }
        auto c = state.hit(x,y);
        Key k = c && c->enabled ? c->key : Key{};
        if (message == WM_LBUTTONDOWN) {
            finishEdit(true);
            SetFocus(hwnd);
            state.focus = {};
            if (state.maxScroll && x >= state.column()+panelWidth-14 && x < state.column()+panelWidth &&
                y >= state.topHeight() && y < state.height-state.bottomHeight()) {
                SetCapture(hwnd);
                scrolling = true; scrollStart = state.scroll; scrollAnchor = y;
                return;
            }
            if (!c || !c->enabled) return;
            pressed = k;
            SetCapture(hwnd);
            if (c->slider()) {
                drag = k; updateDrag(x);
            } else if (k.action == Action::Less || k.action == Action::MoreDelay || k.action == Action::Trim) {
                perform(k,(w & MK_SHIFT) != 0);
                SetTimer(hwnd,repeatTimer,420,nullptr);
            }
            repaint();
        } else if (message == WM_MOUSEMOVE) {
            if (scrolling) {
                auto body = std::max(80.f,state.height-state.topHeight()-state.bottomHeight());
                state.scroll = std::clamp(scrollStart+int((y-scrollAnchor)*(body+state.maxScroll)/body),0,state.maxScroll);
                repaint();
            } else if (drag.action != Action::None) updateDrag(x);
            else setHover(k);
        } else if (message == WM_LBUTTONUP) {
            auto down = pressed;
            if (drag.action != Action::None) updateDrag(x);
            if (GetCapture() == hwnd) ReleaseCapture();
            if (down == k && k.action != Action::None && k.action != Action::Less && k.action != Action::MoreDelay &&
                k.action != Action::Trim && c && !c->slider()) perform(k,(w & MK_SHIFT)!=0);
        }
    }

    LRESULT handle(UINT message, WPARAM w, LPARAM l) {
        if (message == taskbarCreated) { trayAdded = false; addTray(); return 0; }
        switch (message) {
            case WM_NCHITTEST:
                if (state.setup.active) {
                    POINT at{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                    ScreenToClient(hwnd,&at);
                    auto x = at.x/scale, y = at.y/scale;
                    if (y >= 0 && y < state.topHeight() && x < state.column()+364 && !state.hit(x,y))
                        return HTCAPTION;
                }
                break;
            case WM_GETOBJECT:
                if (LONG(l) == OBJID_CLIENT && accessibility)
                    return LresultFromObject(IID_IAccessible,w,accessibility.get());
                break;
            case accessibleAction: {
                Key key{Action(LOWORD(w)),int(SHORT(HIWORD(w)))};
                auto c = state.control(key);
                if (!IsWindowVisible(hwnd) || !c || !c->enabled) return 0;
                if (l >= 0 && c->value >= 0 && l <= c->maximum) setNumber(key,int(l));
                else if (l == -1 && c->slider()) {
                    auto action = key.action == Action::Master ? Action::MasterNumber :
                                  key.action == Action::Gain ? Action::GainNumber : Action::VideoNumber;
                    beginEdit({action,key.arg},EditMode::Number);
                } else if (l == -1) perform(key);
                return 0;
            }
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: {
                PAINTSTRUCT paint{};
                BeginPaint(hwnd,&paint);
                try {
                    surface.draw(hwnd,state);
                    lastDraw = clockNow();
                } catch (...) {
                    surface.reset();
                    EndPaint(hwnd,&paint);
                    throw;
                }
                EndPaint(hwnd,&paint);
                return 0;
            }
            case WM_TIMER:
                if (w == tickTimer) poll();
                if (w == saveTimer) saveNow();
                if (w == repeatTimer && pressed.action != Action::None) {
                    auto c = state.control(pressed);
                    if (c && c->rect.contains(lastCursor.x/scale,lastCursor.y/scale))
                        perform(pressed,GetKeyState(VK_SHIFT)<0);
                    SetTimer(hwnd,repeatTimer,80,nullptr);
                }
                return 0;
            case WM_MOUSELEAVE: tracking = false; setHover({}); return 0;
            case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: pointer(message,w,l); return 0;
            case WM_CAPTURECHANGED: case WM_CANCELMODE:
                drag = pressed = {}; scrolling = false;
                KillTimer(hwnd,repeatTimer);
                return 0;
            case WM_MOUSEWHEEL:
                scrollBy(-MulDiv(GET_WHEEL_DELTA_WPARAM(w),54,WHEEL_DELTA)); return 0;
            case WM_SETCURSOR:
                if (LOWORD(l) == HTCLIENT && state.hover.action != Action::None) {
                    SetCursor(LoadCursorW(nullptr,IDC_HAND)); return TRUE;
                }
                break;
            case WM_CONTEXTMENU: {
                POINT at{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                if (at.x == -1 && at.y == -1) at = anchorFor(state.focus);
                trayMenu(at); return 0;
            }
            case WM_KEYDOWN:
                if (!(l & (1<<30)) || (w >= VK_LEFT && w <= VK_DOWN) || w == VK_TAB) keyboard(w);
                return 0;
            case WM_DPICHANGED: case WM_DISPLAYCHANGE: case WM_SETTINGCHANGE:
                if (IsWindowVisible(hwnd) && !positioning) {
                    HMONITOR target = nullptr;
                    if (state.setup.active && message == WM_DPICHANGED && l)
                        target = MonitorFromRect(reinterpret_cast<RECT*>(l),MONITOR_DEFAULTTONEAREST);
                    surface.reset(); position(target); repaint();
                }
                return 0;
            case WM_POWERBROADCAST:
                if (w == PBT_APMRESUMEAUTOMATIC) audio.resume();
                if (w == PBT_APMRESUMESUSPEND) audio.refresh();
                if (w == PBT_APMSUSPEND) {
                    if (state.sync != SyncMode::Off) stopSync();
                    audio.cancelMeasurement();
                }
                return TRUE;
            case WM_ACTIVATE:
                if (LOWORD(w) == WA_INACTIVE && !inMenu) PostMessageW(hwnd,deferHide,0,0);
                return 0;
            case deferHide:
                if (GetForegroundWindow() != hwnd && !inMenu && !state.setup.active &&
                    !state.settings.pin && IsWindowVisible(hwnd)) hide();
                return 0;
            case commitEditor: if (editor && HWND(l) == editor) finishEdit(w != 0); return 0;
            case trayMessage:
                switch (LOWORD(l)) {
                    case NIN_SELECT: case NIN_KEYSELECT: if (IsWindowVisible(hwnd)) hide(); else show(); break;
                    case WM_CONTEXTMENU: trayMenu({GET_X_LPARAM(w),GET_Y_LPARAM(w)}); break;
                }
                return 0;
            case showWidget: show(); return 0;
            case showSetup: beginSetup(); show(); return 0;
            case WM_QUERYENDSESSION: saveNow(); return TRUE;
            case WM_ENDSESSION: if (w) quit(); return 0;
            case WM_CLOSE: if (trayAdded) hide(); else quit(); return 0;
            case quitWidget: quit(); return 0;
            case WM_DESTROY:
                if (accessibility) accessibility->detach();
                PostQuitMessage(0); return 0;
        }
        return DefWindowProcW(hwnd,message,w,l);
    }

    void quit() {
        if (quitting) return;
        quitting = true;
        finishEdit(true);
        stop();
        saveNow();
        persistActivity(true);
        viewer.stop();
        if (trayAdded) Shell_NotifyIconW(NIM_DELETE,&tray);
        DestroyWindow(hwnd);
    }

    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l) noexcept {
        auto* self = reinterpret_cast<Widget*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Widget*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd = window;
            SetWindowLongPtrW(window,GWLP_USERDATA,LONG_PTR(self));
        }
        if (!self) return DefWindowProcW(window,message,w,l);
        try { return self->handle(message,w,l); }
        catch (...) {
            self->notify(L"Action unavailable. " + errorText(winrt::to_hresult()));
            return 0;
        }
    }

public:
    Widget(const Options& args, wstring key) : options(args), windowClass(std::move(key)) {}
    int run() {
        auto instance = GetModuleHandleW(nullptr);
        trayIcon = static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(1),IMAGE_ICON,
                           GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
        WNDCLASSEXW cls{sizeof cls};
        cls.hInstance = instance;
        cls.lpszClassName = windowClass.c_str();
        cls.hCursor = LoadCursorW(nullptr,IDC_ARROW);
        cls.hIcon = trayIcon;
        cls.lpfnWndProc = proc;
        if (!RegisterClassExW(&cls)) winrt::throw_last_error();
        if (!CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,windowClass.c_str(),appName,
                 WS_POPUP | WS_CLIPCHILDREN,0,0,panelWidth,panelHeight,
                 nullptr,nullptr,instance,this)) winrt::throw_last_error();
        // Windows 11 rounds the outer frame. Older releases retain a square shell.
        DWORD rounding = 2;
        DwmSetWindowAttribute(hwnd,33,&rounding,sizeof rounding);
        MARGINS margins{1,1,1,1};
        DwmExtendFrameIntoClientArea(hwnd,&margins);
        addTray();
        initTooltip();
        accessibility.attach(new Accessible(hwnd,state,[this](Key key, int value) {
            PostMessageW(hwnd,accessibleAction,MAKEWPARAM(WORD(key.action),WORD(key.arg)),value);
        }));
        auto loaded = loadSettings(options.settings,options.legacy);
        state.settings = std::move(loaded.settings);
        writable = loaded.writable;
        if (!writable) state.saveError = loaded.notice;
        else if (!loaded.notice.empty()) notify(loaded.notice,6000);
        viewer.adjust = [this](int delta) { adjustTime(delta); };
        viewer.showControls = [this] { state.changePage(Page::Video); show(); };
        state.videoEstimate = queueMs(state.settings.profile);
        apply(loaded.fresh);
        poll();
        if (options.setup || (writable && state.settings.setupPending)) beginSetup();
        if (!options.tray || !trayAdded) show();
        MSG msg{};
        while (GetMessageW(&msg,nullptr,0,0)>0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return int(msg.wParam);
    }
};
}

int runWidget(const Options& options) {
    auto key = keyFor(options.settings);
    Handle instance(CreateMutexW(nullptr,FALSE,(L"Local\\"+key).c_str()));
    auto existing = GetLastError() == ERROR_ALREADY_EXISTS;
    if (!instance) winrt::throw_last_error();
    if (options.quit || existing) {
        HWND target = FindWindowW(key.c_str(),nullptr);
        for (int n=0; !target && existing && n<60; ++n) {
            Sleep(40);
            target = FindWindowW(key.c_str(),nullptr);
        }
        if (target && (options.quit || !options.tray)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(target,&pid);
            if (!options.quit) AllowSetForegroundWindow(pid);
            PostMessageW(target,options.quit ? quitWidget : options.setup ? showSetup : showWidget,0,0);
        }
        return target || options.quit ? 0 : 3;
    }
    Widget widget(options,key);
    return widget.run();
}
}
