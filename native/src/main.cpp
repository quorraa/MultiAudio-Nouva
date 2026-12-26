#include "widget.hpp"
#include <winrt/base.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shldisp.h>
#include <exdisp.h>

namespace {
// Optional desktop launch for a terminal whose process group will be closed.
// Ask the interactive shell to open *this executable* with a canonical profile.
// Regular Explorer launches do not need an intermediate process.
void launchFromDesktop(const nouva::Options& options) {
    using winrt::check_hresult;
    using winrt::com_ptr;
    com_ptr<IShellWindows> windows;
    check_hresult(CoCreateInstance(CLSID_ShellWindows,nullptr,CLSCTX_LOCAL_SERVER,
                                   IID_PPV_ARGS(windows.put())));
    VARIANT location{}, empty{};
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long desktop{};
    com_ptr<IDispatch> browser;
    check_hresult(windows->FindWindowSW(&location,&empty,SWC_DESKTOP,&desktop,SWFO_NEEDDISPATCH,browser.put()));
    if (!browser) winrt::throw_hresult(E_UNEXPECTED);
    com_ptr<IShellBrowser> shell;
    check_hresult(browser.as<IServiceProvider>()->QueryService(SID_STopLevelBrowser,IID_PPV_ARGS(shell.put())));
    com_ptr<IShellView> view;
    check_hresult(shell->QueryActiveShellView(view.put()));
    com_ptr<IDispatch> background, application;
    check_hresult(view->GetItemObject(SVGIO_BACKGROUND,IID_PPV_ARGS(background.put())));
    check_hresult(background.as<IShellFolderViewDual>()->get_Application(application.put()));
    auto dispatch = application.as<IShellDispatch2>();
    wchar_t buffer[32768]{};
    auto n = GetModuleFileNameW(nullptr,buffer,DWORD(std::size(buffer)));
    if (!n || n == std::size(buffer)) winrt::throw_last_error();
    std::wstring args = options.setup ? L"--setup" : options.tray ? L"--tray" : L"--show";
    if (options.legacy.empty()) args += L" --config \"" + options.settings.wstring() + L"\"";
    VARIANT params{};
    params.vt = VT_BSTR;
    params.bstrVal = SysAllocString(args.c_str());
    BSTR path = SysAllocString(buffer);
    auto hr = path && params.bstrVal ? dispatch->ShellExecute(path,params,empty,empty,empty) : E_OUTOFMEMORY;
    SysFreeString(path);
    VariantClear(&params);
    check_hresult(hr);
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        INITCOMMONCONTROLSEX common{sizeof common, ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
        InitCommonControlsEx(&common);
        nouva::Options options;
        options.settings = nouva::localFolder() / L"MultiAudioNouva" / L"settings.json";
        options.legacy = nouva::localFolder() / L"MultiOutputAudioTester" / L"config.json";
        int count = 0;
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) winrt::throw_last_error();
        bool invalid = false, independent = false;
        for (int i = 1; i < count; ++i) {
            std::wstring_view arg(args[i]);
            if (arg == L"--tray") options.tray = true;
            else if (arg == L"--setup") options.setup = true;
            else if (arg == L"--independent") independent = true;
            else if (arg == L"--show") options.tray = false;
            else if (arg == L"--quit") options.quit = true;
            else if (arg == L"--config" && i + 1 < count && *args[i+1]) {
                options.settings = nouva::fs::absolute(args[++i]).lexically_normal();
                options.legacy.clear();
            } else invalid = true;
        }
        LocalFree(args);
        if (invalid || (options.setup && (options.tray || options.quit))) {
            MessageBoxW(nullptr,L"MultiAudioNouva.exe [--show | --setup | --tray | --quit] [--independent] [--config path]",
                        L"MultiAudio Nouva",MB_ICONINFORMATION);
            return 2;
        }
        int result = 0;
        if (independent && !options.quit) launchFromDesktop(options);
        else result = nouva::runWidget(options);
        winrt::uninit_apartment();
        return result;
    } catch (...) {
        auto error = nouva::errorText(winrt::to_hresult());
        MessageBoxW(nullptr,error.c_str(),L"Nouva couldn't start",MB_ICONERROR);
        return 1;
    }
}
