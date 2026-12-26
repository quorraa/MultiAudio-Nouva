#include "platform.hpp"
#include "surface.hpp"
#include <winrt/base.h>
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <oleacc.h>

using namespace nouva;
namespace {
struct Instance {
    Handle proc;
    DWORD pid;
    static PROCESS_INFORMATION spawn(const fs::path& exe, const fs::path& file, const wchar_t* arg,
                                     HANDLE job = nullptr) {
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        auto command = L"\"" + exe.wstring() + L"\" --config \"" + file.wstring() + L"\" " + arg;
        if (!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,job ? CREATE_SUSPENDED : 0,
                            nullptr,nullptr,&si,&pi))
            winrt::throw_last_error();
        if (job && (!AssignProcessToJobObject(job,pi.hProcess) || ResumeThread(pi.hThread) == DWORD(-1))) {
            auto error = GetLastError();
            TerminateProcess(pi.hProcess,42);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        CloseHandle(pi.hThread);
        return pi;
    }
    explicit Instance(PROCESS_INFORMATION pi) : proc(pi.hProcess), pid(pi.dwProcessId) {}
    ~Instance() {
        if (WaitForSingleObject(proc,0) == WAIT_TIMEOUT) {
            TerminateProcess(proc,42);
            WaitForSingleObject(proc,2000);
        }
    }
    void waitExit() const {
        DWORD result{};
        if (WaitForSingleObject(proc,4500) != WAIT_OBJECT_0 ||
            !GetExitCodeProcess(proc,&result) || result != 0) throw std::runtime_error("Widget did not exit normally");
    }
    HWND widget() const {
        HWND w = nullptr;
        while ((w = FindWindowExW(nullptr,w,nullptr,L"MultiAudio Nouva")) != nullptr) {
            DWORD owner{};
            GetWindowThreadProcessId(w,&owner);
            if (owner == pid) return w;
        }
        return nullptr;
    }
};

void send(HWND window, UINT msg, WPARAM w = 0, LPARAM l = 0) {
    DWORD_PTR result{};
    if (!SendMessageTimeoutW(window,msg,w,l,SMTO_ABORTIFHUNG,2000,&result))
        throw std::runtime_error("The widget did not respond");
}

template<class F> void until(F condition, const char* reason) {
    auto deadline = clockNow()+7*sec;
    while (!condition()) {
        if (clockNow()>deadline) throw std::runtime_error(reason);
        Sleep(30);
    }
}

std::string sessionLog(const fs::path& file) {
    std::ifstream stream(fs::path(file.wstring()+L".session.log"),std::ios::binary);
    return {std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>()};
}

PROCESS_INFORMATION independent(const fs::path& exe, const fs::path& file) {
    {
        Handle job(CreateJobObjectW(nullptr,nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job,JobObjectExtendedLimitInformation,&info,sizeof info))
            winrt::throw_last_error();
        Instance launcher(Instance::spawn(exe,file,L"--independent --tray",job));
        launcher.waitExit();
    } // Every remaining process in the launcher's job is killed here.
    DWORD pid = 0;
    until([&] {
        return sscanf_s(sessionLog(file).c_str(),"MultiAudio Nouva %lu",&pid) == 1 && pid;
    }, "No independent tray session after launcher job teardown");
    PROCESS_INFORMATION pi{};
    pi.dwProcessId = pid;
    pi.hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,FALSE,pid);
    if (!pi.hProcess) winrt::throw_last_error();
    wchar_t path[32768]{};
    DWORD size = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(pi.hProcess,0,path,&size) || !fs::equivalent(exe,path)) {
        CloseHandle(pi.hProcess);
        throw std::runtime_error("Unexpected process for disposable profile");
    }
    return pi;
}

void checkAccessible(HWND window, const fs::path& file) {
    winrt::com_ptr<IAccessible> tree;
    winrt::check_hresult(AccessibleObjectFromWindow(window,DWORD(OBJID_CLIENT),IID_PPV_ARGS(tree.put())));
    long count{};
    winrt::check_hresult(tree->get_accChildCount(&count));
    int sliders = 0;
    bool master = false;
    for (long i = 1; i <= count; ++i) {
        VARIANT item{}, role{};
        item.vt = VT_I4;
        item.lVal = i;
        BSTR name{};
        winrt::check_hresult(tree->get_accName(item,&name));
        auto named = SysStringLen(name) > 0;
        SysFreeString(name);
        if (!named) throw std::runtime_error("Missing accessible name");
        winrt::check_hresult(tree->get_accRole(item,&role));
        if (role.vt != VT_I4 || role.lVal != ROLE_SYSTEM_SLIDER) continue;
        ++sliders;
        long x{}, y{}, w{}, h{};
        winrt::check_hresult(tree->accLocation(&x,&y,&w,&h,item));
        VARIANT hit{};
        winrt::check_hresult(tree->accHitTest(x+w/2,y+h/2,&hit));
        if (hit.vt!=VT_I4 || hit.lVal!=i) throw std::runtime_error("Incorrect accessible bounds");
        BSTR value{};
        winrt::check_hresult(tree->get_accValue(item,&value));
        bool isMaster = value && !wcscmp(value,L"30%");
        SysFreeString(value);
        if (isMaster) {
            BSTR update = SysAllocString(L"36%");
            HRESULT hr = tree->put_accValue(item,update);
            SysFreeString(update);
            winrt::check_hresult(hr);
            master = true;
        }
    }
    if (!master || sliders != 2) throw std::runtime_error("Unexpected accessibility tree");
    until([&]{ return loadSettings(file).settings.master == 36; },"Accessible value did not commit");
    std::cout << "PASS MSAA control names, slider values, screen geometry, hit testing and adjustment\n";
}

void checkPictureReductions(HWND window, const fs::path& file) {
    winrt::com_ptr<IAccessible> tree;
    winrt::check_hresult(AccessibleObjectFromWindow(window,DWORD(OBJID_CLIENT),IID_PPV_ARGS(tree.put())));
    auto mode = [&](const wchar_t* label, bool select) {
        long count{};
        winrt::check_hresult(tree->get_accChildCount(&count));
        for (long i = 1; i <= count; ++i) {
            VARIANT item{}, role{}, state{};
            item.vt = VT_I4;
            item.lVal = i;
            BSTR name{};
            winrt::check_hresult(tree->get_accName(item,&name));
            bool match = name && !wcscmp(label,name);
            SysFreeString(name);
            if (!match) continue;
            winrt::check_hresult(tree->get_accRole(item,&role));
            if (role.vt != VT_I4 || role.lVal != ROLE_SYSTEM_RADIOBUTTON)
                throw std::runtime_error("Viewer mode has the wrong role");
            if (select) winrt::check_hresult(tree->accDoDefaultAction(item));
            winrt::check_hresult(tree->get_accState(item,&state));
            return (state.lVal & STATE_SYSTEM_CHECKED) != 0;
        }
        throw std::runtime_error("Missing viewer mode");
    };
    if (!mode(L"Over player",false) || mode(L"Separate viewer",false))
        throw std::runtime_error("Over player should be selected initially");
    mode(L"Separate viewer",true);
    until([&]{ return mode(L"Separate viewer",false) && !mode(L"Over player",false); },
          "Could not select a separate viewer");
    mode(L"Over player",true);
    until([&]{ return mode(L"Over player",false) && !mode(L"Separate viewer",false); },
          "Could not restore the player overlay");
    std::cout << "PASS MSAA viewer modes, default selection and switching before capture\n";
    for (int delta : {-10,-1}) {
        auto before = loadSettings(file).settings.videoManual;
        auto expected = before + delta;
        if (expected < 0) throw std::runtime_error("Picture fixture lacks delay");
        long count{};
        winrt::check_hresult(tree->get_accChildCount(&count));
        bool found = false;
        for (long i = 1; i <= count; ++i) {
            VARIANT item{};
            item.vt = VT_I4;
            item.lVal = i;
            BSTR name{};
            winrt::check_hresult(tree->get_accName(item,&name));
            bool match = name && std::to_wstring(delta) == name;
            SysFreeString(name);
            if (!match) continue;
            winrt::check_hresult(tree->accDoDefaultAction(item));
            found = true;
            break;
        }
        if (!found) throw std::runtime_error("Missing accessible picture control");
        until([&]{ return loadSettings(file).settings.videoManual == expected; },
              "Negative picture adjustment through MSAA failed");
    }
    std::cout << "PASS MSAA -10 ms and -1 ms picture reductions via accDoDefaultAction\n";
}

// Drive only the isolated profile's own accessible controls. A speaker is
// selected for persistence testing, but neither Test nor Play is invoked.
void exerciseSetup(const fs::path& exe) {
    auto file = fs::current_path()/L"first launch"/L"guide.json";
    auto command = [&](const wchar_t* flag) {
        Instance request(Instance::spawn(exe,file,flag));
        request.waitExit();
    };
    auto open = [&](const Instance& instance) {
        HWND window{};
        until([&] { window=instance.widget(); return window && IsWindowVisible(window); },
              "No setup window for custom profile");
        return window;
    };
    Instance first(Instance::spawn(exe,file,L"--show"));
    auto window = open(first);
    auto control = [&](const wchar_t* name, bool invoke, long wantedRole = 0) {
        winrt::com_ptr<IAccessible> tree;
        winrt::check_hresult(AccessibleObjectFromWindow(window,DWORD(OBJID_CLIENT),IID_PPV_ARGS(tree.put())));
        long count = 0;
        winrt::check_hresult(tree->get_accChildCount(&count));
        for (long n=1; n<=count; ++n) {
            VARIANT item{}, role{}, state{};
            item.vt = VT_I4;
            item.lVal = n;
            BSTR text{};
            if (FAILED(tree->get_accName(item,&text))) continue;
            bool match = !name || (text && !wcscmp(text,name));
            SysFreeString(text);
            if (!match || FAILED(tree->get_accRole(item,&role)) || (wantedRole && role.lVal != wantedRole)) continue;
            if (!invoke) return true;
            if (FAILED(tree->get_accState(item,&state)) || state.lVal & STATE_SYSTEM_UNAVAILABLE) continue;
            long x{},y{},w{},h{};
            VARIANT hit{};
            winrt::check_hresult(tree->accLocation(&x,&y,&w,&h,item));
            winrt::check_hresult(tree->accHitTest(x+w/2,y+h/2,&hit));
            if (hit.vt!=VT_I4 || hit.lVal!=n) throw std::runtime_error("Setup hit target misses its MSAA location");
            winrt::check_hresult(tree->accDoDefaultAction(item));
            return true;
        }
        return false;
    };
    auto activate = [&](const wchar_t* name) {
        until([&] { return control(name,true); },"Expected setup control did not become available");
        Sleep(80);
    };
    until([&] { return control(L"Test tone",false,ROLE_SYSTEM_RADIOBUTTON); },"Missing setup page");
    MONITORINFO monitor{sizeof monitor};
    GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);
    auto desk = monitor.rcWork;
    auto size = ui::fitSetup(desk.right-desk.left,desk.bottom-desk.top,GetDpiForWindow(window));
    RECT bounds{};
    GetWindowRect(window,&bounds);
    if (bounds.right-bounds.left != size.width || bounds.bottom-bounds.top != size.height ||
        std::abs(bounds.left+bounds.right-desk.left-desk.right)>1 ||
        std::abs(bounds.top+bounds.bottom-desk.top-desk.bottom)>1 ||
        (GetWindowLongPtrW(window,GWL_EXSTYLE) & WS_EX_TOPMOST))
        throw std::runtime_error("Guide not centered or incorrectly topmost");
    std::cout << "PASS Centered " << size.width << "x" << size.height << " setup on "
              << desk.right-desk.left << "x" << desk.bottom-desk.top << " work area\n";
    until([&] { return fs::exists(file) && loadSettings(file).settings.setupPending; },"Missing pending guide");
    send(window,WM_KEYDOWN,VK_SPACE);
    activate(L"Test tone");
    {
        winrt::com_ptr<IAccessible> tree;
        winrt::check_hresult(AccessibleObjectFromWindow(window,DWORD(OBJID_CLIENT),IID_PPV_ARGS(tree.put())));
        VARIANT self{};
        self.vt = VT_I4;
        BSTR info{};
        winrt::check_hresult(tree->get_accDescription(self,&info));
        bool explained = info && wcsstr(info,L"440 Hz");
        SysFreeString(info);
        if (!explained) throw std::runtime_error("Missing accessible source instructions");
    }
    activate(L"Choose speakers");
    activate(L"Back");
    activate(L"Skip setup");
    until([&] { return control(L"Setup guide",false); },"No replay button in empty mixer");
    if (!(GetWindowLongPtrW(window,GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        throw std::runtime_error("Setup did not restore the tray window style");
    if (loadSettings(file).settings != Settings{}) throw std::runtime_error("Skipping changed routing");
    activate(L"Setup guide");
    activate(L"Test tone");
    activate(L"Choose speakers");
    until([&] { return control(L"Review setup",false); },"No speakers page");
    if (control(nullptr,true,ROLE_SYSTEM_CHECKBUTTON)) {
        activate(L"Review setup");
        until([&] { return control(L"Save and open Mix",false); },"Missing review");
        if (loadSettings(file).settings != Settings{}) throw std::runtime_error("Draft leaked before Save");
        // Block the atomic replacement once. Keep the draft intact for retry.
        auto obstacle = fs::path(file.wstring()+L".tmp");
        fs::create_directory(obstacle);
        activate(L"Save and open Mix");
        until([&] { return control(L"Retry saving",false); },"No recovery for failed setup save");
        if (loadSettings(file).settings != Settings{}) throw std::runtime_error("Failed save changed routing");
        fs::remove(obstacle);
        activate(L"Retry saving");
        until([&] { return control(L"Master volume",false); },"Did not reach Mix");
        auto saved = loadSettings(file).settings;
        if (saved.input != Input::Tone || saved.master != 20 || saved.setupPending || saved.routes.size()!=1)
            throw std::runtime_error("Guide settings did not commit");
        std::cout << "PASS First launch, draft isolation, speaker selection, failed save and retry to Mix\n";
    } else {
        activate(L"Skip setup");
        std::cout << "SKIP Positive setup save requires one connected playback endpoint\n";
    }
    auto previous = loadSettings(file).settings;
    command(L"--setup");
    activate(L"Input");
    send(window,WM_KEYDOWN,VK_ESCAPE);
    until([&] { return control(L"Master volume",false); },"Escape failed to leave setup");
    command(L"--quit");
    first.waitExit();
    if (sessionLog(file).find("Playback requested.") != std::string::npos || loadSettings(file).settings != previous)
        throw std::runtime_error("Setup started playback or replaced the saved mix");
    Instance again(Instance::spawn(exe,file,L"--show"));
    window = open(again);
    until([&] { return control(L"Master volume",false); },"Setup repeated on second launch");
    command(L"--quit");
    again.waitExit();
    std::cout << "PASS Setup skip, replay in same process, Escape, quiet transport and second launch\n";
}

void exercise(const fs::path& exe) {
    fs::path file = fs::current_path()/L"widget test"/L"test.json";
    Settings s;
    s.input = Input::Tone;
    s.routes = {{L"unavailable-mock-output",0,10,true}};
    s.pin = true; s.master = 30;
    wstring err;
    if (!saveSettings(file,s,err)) throw std::runtime_error("Could not create fixture");
    Instance first(independent(exe,file));
    HWND w = nullptr;
    until([&]{ w=first.widget(); return w!=nullptr; },"Tray window did not initialize");
    Sleep(280);
    if (IsWindowVisible(w)) throw std::runtime_error("Unexpected window in tray-only mode");
    auto command = [&](const wchar_t* flag) {
        Instance second(Instance::spawn(exe,file,flag));
        second.waitExit();
    };
    command(L"--show");
    until([&] { return IsWindowVisible(w); },"Second launch failed to reveal the widget");
    auto click = [&](int x, int y) {
        RECT rect{};
        GetClientRect(w,&rect);
        auto p = MAKELPARAM(MulDiv(x,rect.right,416),MulDiv(y,rect.right,416));
        send(w,WM_LBUTTONDOWN,MK_LBUTTON,p);
        send(w,WM_LBUTTONUP,0,p);
        Sleep(70);
    };
    Sleep(150);
    checkAccessible(w,file);
    click(255,31); // Start the intentionally inaudible fixture with no real devices.
    until([&] { return sessionLog(file).find("Playback requested.") != std::string::npos; },
          "Missing fresh activity after launcher's job teardown");
    click(31,277);
    until([&] { return !loadSettings(file).settings.routes.at(0).muted; },"Unmute did not commit");
    click(31,277);
    until([&] { return loadSettings(file).settings.routes.at(0).muted; },"Mute did not commit");
    click(380,277); // +1 ms for first speaker.
    until([&]{ return loadSettings(file).settings.routes.at(0).delayMs == 11; },"Live delay edit was not saved");
    click(324,277);
    auto edit = FindWindowExW(w,nullptr,L"Edit",nullptr);
    if (!edit) throw std::runtime_error("No native delay editor");
    send(edit,WM_SETTEXT,0,LPARAM(L"126"));
    send(edit,WM_KEYDOWN,VK_RETURN);
    until([&]{ return loadSettings(file).settings.routes.at(0).delayMs == 126; },"Exact numeric entry did not commit");
    RECT rect{};
    GetClientRect(w,&rect);
    int tab = MulDiv(rect.bottom,416,rect.right)-25;
    click(155,tab);
    click(85,186); // Live mode.
    until([&]{ return loadSettings(file).settings.profile == Profile::Live; },"Buffer mode change was not applied");
    click(251,tab);
    click(290,195); // Fixed picture delay.
    until([&]{ return !loadSettings(file).settings.videoAuto; },"Video mode change was not saved");
    checkPictureReductions(w,file);
    click(362,tab);
    click(50,tab);
    click(255,31);
    send(w,WM_CLOSE);
    until([&]{ return !IsWindowVisible(w); },"Close did not return to tray");
    if (WaitForSingleObject(first.proc,0)!=WAIT_TIMEOUT) throw std::runtime_error("Hide exited the app");
    command(L"--show");
    until([&] { return IsWindowVisible(w); },"Reveal after hide failed");
    Sleep(100);
    click(177,95); // Dirty master value immediately before graceful quit.
    command(L"--quit");
    first.waitExit();
    if (sessionLog(file).find("Quit.") == std::string::npos) throw std::runtime_error("Quit log missing");
    auto saved = loadSettings(file);
    if (!saved.writable || saved.settings.master < 47 || saved.settings.master > 52 ||
        saved.settings.routes[0].delayMs!=126 || !saved.settings.routes[0].muted)
        throw std::runtime_error("Final settings did not survive quit");
    std::cout << "PASS Tray, launcher job teardown, fresh log, second launch, mute, numeric entry, tabs, hide and quit flush\n";
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc!=2) return 2;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        exerciseSetup(argv[1]);
        exercise(argv[1]);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    } catch (const winrt::hresult_error& e) {
        std::wcerr << e.message().c_str() << '\n';
        return 1;
    }
}
