#include "viewer.hpp"
#include "viewer_input.hpp"
#include <dwmapi.h>
#include <windowsx.h>
#include <winrt/base.h>
#include <iostream>
#include <thread>
using namespace nouva;

// Mozilla's Windows occlusion check ignores nonrectangular windows. The
// viewer must still span every edge and accept input across the picture.
bool viewerShape(HWND window, bool mozilla) {
    RECT r{}, bounds{};
    if (!GetWindowRect(window, &r)) return false;
    auto region = CreateRectRgn(0, 0, 0, 0);
    if (!region) return false;
    auto kind = GetWindowRgn(window, region);
    int width = r.right-r.left, height = r.bottom-r.top;
    RECT expected{0,0,width,height};
    bool fits = GetRgnBox(region,&bounds) == COMPLEXREGION && EqualRect(&expected,&bounds) &&
                PtInRegion(region,0,height/2) && PtInRegion(region,width-1,height/2) &&
                PtInRegion(region,width/2,0) && PtInRegion(region,width/2,height-1) &&
                PtInRegion(region,width/2,height/2);
    DeleteObject(region);
    if (mozilla ? kind == COMPLEXREGION && fits : kind != COMPLEXREGION) return true;
    std::cerr << "Unexpected viewer region type " << kind << ", bounds " << bounds.left << ","
              << bounds.top << " to " << bounds.right << "x" << bounds.bottom
              << " for " << width << "x" << height << '\n';
    return false;
}

LRESULT CALLBACK testWindow(HWND h, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(h, &paint);
        RECT r{};
        GetClientRect(h, &r);
        FillRect(dc, &r, HBRUSH(GetStockObject(WHITE_BRUSH)));
        LONG left = LONG((clockNow() / ms / 4) % std::max(1L, r.right - 60));
        RECT bar{left, 20, left + 60, r.bottom - 20};
        HBRUSH blue = CreateSolidBrush(RGB(18,40,210));
        FillRect(dc, &bar, blue);
        DeleteObject(blue);
        EndPaint(h, &paint);
        return 0;
    }
    return DefWindowProcW(h, message, w, l);
}

// Direct messages to the test viewer, then inspect only the synthetic
// source's queue. No global mouse input or pointer movement is needed.
bool centerClick(HWND pane, HWND source, bool delivered) {
    RECT view{}, bounds{};
    if (!GetClientRect(pane,&view) || !GetClientRect(source,&bounds)) return false;
    auto point = MAKELPARAM(view.right/2,view.bottom/2);
    SendMessageW(pane,WM_LBUTTONDOWN,MK_LBUTTON,point);
    SendMessageW(pane,WM_LBUTTONUP,0,point);
    MSG event{};
    for (auto message : {WM_LBUTTONDOWN,WM_LBUTTONUP}) {
        if (!PeekMessageW(&event,source,message,message,PM_REMOVE)) {
            if (delivered) return false;
            continue;
        }
        if (!delivered || event.hwnd != source || std::abs(GET_X_LPARAM(event.lParam)-bounds.right/2) > 1 ||
            std::abs(GET_Y_LPARAM(event.lParam)-bounds.bottom/2) > 1) return false;
    }
    return true;
}

bool checkPointer(Viewer& viewer, HWND source) {
    auto pane = viewer.testHandle();
    RECT client{};
    GetClientRect(pane,&client);
    int cx = client.right/2, cy = client.bottom/2;
    double scale = std::min(client.right/480.,client.bottom/240.);
    // A window handle alone is insufficient if the selected process exits.
    ViewerInput stale;
    stale.pane = pane;
    stale.source = source;
    stale.pid = GetCurrentProcessId() ^ 1;
    stale.picture = PictureArea::fit(client.right,client.bottom,480,240,480,240);
    POINT wrongOwner{cx,cy};
    if (stale.destination(wrongOwner)) return false;
    EnableWindow(source,FALSE);
    bool ignored = centerClick(pane,source,false);
    EnableWindow(source,TRUE);
    if (!ignored) return false;
    auto send = [&](UINT message, WPARAM keys, int x, int y) {
        SendMessageW(pane,message,keys,MAKELPARAM(x,y));
    };
    auto expect = [&](HWND target, UINT message, WPARAM keys, int x, int y) {
        MSG event{};
        if (PeekMessageW(&event,target,message,message,PM_REMOVE) && event.hwnd == target &&
            event.wParam == keys && std::abs(GET_X_LPARAM(event.lParam)-x) <= 1 &&
            std::abs(GET_Y_LPARAM(event.lParam)-y) <= 1) return true;
        std::cerr << "Expected pointer message " << message << " at " << x << "," << y
                  << " got " << event.message << " at " << GET_X_LPARAM(event.lParam) << ","
                  << GET_Y_LPARAM(event.lParam) << '\n';
        return false;
    };
    auto quiet = [&] {
        MSG event{};
        return !PeekMessageW(&event,source,WM_LBUTTONDOWN,WM_MBUTTONDBLCLK,PM_REMOVE);
    };
    // The 2:1 source is letterboxed. A press outside must never release inside.
    if (cy-120*scale < 2) return false;
    send(WM_LBUTTONDOWN,MK_LBUTTON,cx,0);
    send(WM_LBUTTONUP,0,cx,cy);
    if (!quiet()) return false;
    int controls = 0;
    viewer.showControls = [&] { ++controls; };
    send(WM_RBUTTONDOWN,MK_SHIFT|MK_RBUTTON,cx,cy);
    send(WM_RBUTTONUP,0,cx,cy);
    viewer.showControls = {};
    if (controls != 1 || !quiet() || GetCapture() == pane) return false;
    send(WM_RBUTTONDOWN,MK_RBUTTON,cx,cy);
    send(WM_RBUTTONUP,0,cx,cy);
    send(WM_MBUTTONDOWN,MK_MBUTTON|MK_CONTROL,cx,cy);
    send(WM_MBUTTONUP,MK_CONTROL,cx,cy);
    if (!expect(source,WM_RBUTTONDOWN,MK_RBUTTON,240,120) ||
        !expect(source,WM_RBUTTONUP,0,240,120) ||
        !expect(source,WM_MBUTTONDOWN,MK_MBUTTON|MK_CONTROL,240,120) ||
        !expect(source,WM_MBUTTONUP,MK_CONTROL,240,120)) return false;
    auto child = CreateWindowExW(0,L"Nouva.SyntheticSource",L"Test seek bar",WS_CHILD|WS_VISIBLE,
                                 180,90,120,60,source,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!child) return false;
    send(WM_MOUSEMOVE,0,cx,cy);
    if (!expect(child,WM_MOUSEMOVE,0,60,30)) return false;
    send(WM_LBUTTONDOWN,MK_LBUTTON,cx,cy);
    if (GetCapture() != pane || !expect(child,WM_LBUTTONDOWN,MK_LBUTTON,60,30)) return false;
    // Cross the child boundary. The original target owns the whole drag.
    int end = cx + int(std::lround(100*scale));
    send(WM_MOUSEMOVE,MK_LBUTTON,end,cy);
    send(WM_LBUTTONUP,0,end,cy);
    if (!expect(child,WM_MOUSEMOVE,MK_LBUTTON,160,30) || !expect(child,WM_LBUTTONUP,0,160,30) ||
        !expect(child,WM_MOUSELEAVE,0,0,0) || GetCapture() == pane) return false;
    send(WM_LBUTTONDBLCLK,MK_LBUTTON,cx,cy);
    send(WM_LBUTTONUP,0,cx,cy);
    if (!expect(child,WM_LBUTTONDBLCLK,MK_LBUTTON,60,30) ||
        !expect(child,WM_LBUTTONUP,0,60,30) || (GetWindowLongPtrW(pane,GWL_STYLE) & WS_POPUP)) return false;
    EnableWindow(child,FALSE);
    send(WM_LBUTTONDOWN,MK_LBUTTON,cx,cy);
    send(WM_LBUTTONUP,0,cx,cy);
    if (!quiet()) return false;
    EnableWindow(child,TRUE);
    send(WM_LBUTTONDOWN,MK_LBUTTON,cx,cy);
    if (!expect(child,WM_LBUTTONDOWN,MK_LBUTTON,60,30)) return false;
    ReleaseCapture();
    send(WM_LBUTTONUP,0,cx,cy);
    if (!expect(child,WM_CANCELMODE,0,0,0) || !quiet()) return false;
    DestroyWindow(child);
    std::cout << "PASS Targeted clicks, hover, drag, double-click, matte, stale PID, disabled targets and capture loss\n";
    return true;
}

// The delayed layer must keep Windows' real hit target, even after the
// source is moved, covered, disabled or resized. Never inject desktop input.
bool checkOverPlayer(Viewer& viewer, HWND source, auto& pump) {
    SetWindowPos(source,HWND_TOPMOST,54,55,480,240,SWP_NOACTIVATE);
    if (!viewer.setOverPlayer(true)) return false;
    auto pane = viewer.testHandle();
    constexpr DWORD passive = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if (!pane || IsWindowVisible(pane) || (GetWindowLongPtrW(pane,GWL_EXSTYLE)&passive) != passive)
        return false;
    auto aligned = [&] {
        RECT a{}, b{};
        if (!IsWindowVisible(pane) || !GetWindowRect(pane,&a) || !GetWindowRect(source,&b) ||
            !EqualRect(&a,&b) || GetWindow(source,GW_HWNDPREV) != pane || !viewerShape(pane,true))
            return false;
        for (POINT point : {POINT{a.left+12,a.top+20},POINT{(a.left+a.right)/2,(a.top+a.bottom)/2},
                            POINT{a.right-12,a.bottom-20}})
            if (WindowFromPoint(point) != source) return false;
        return true;
    };
    pump(740);
    if (!aligned() || viewer.frameAgeMs()<180 || viewer.presented()<3 ||
        std::abs(viewer.testBarFraction()-60./480) > .018) return false;
    // Even a message addressed directly to the overlay must not double-post.
    if (!centerClick(pane,source,false)) return false;
    auto other = CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,L"Nouva.SyntheticSource",
        L"Unrelated popup",WS_POPUP|WS_VISIBLE,150,100,150,96,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!other) return false;
    SetWindowPos(other,pane,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
    pump(140);
    bool belowPopup = GetWindow(source,GW_HWNDPREV) == pane && WindowFromPoint({170,130}) == other;
    DestroyWindow(other);
    if (!belowPopup) return false;
    SetWindowPos(source,nullptr,123,91,560,310,SWP_NOZORDER|SWP_NOACTIVATE);
    pump(75);
    if (IsWindowVisible(pane)) return false; // The old frame doesn't fit.
    pump(680);
    if (!aligned() || std::abs(viewer.testBarFraction()-60./560) > .018) return false;
    EnableWindow(source,FALSE);
    pump(100);
    if (IsWindowVisible(pane)) return false;
    EnableWindow(source,TRUE);
    pump(160);
    if (!aligned()) return false;
    ShowWindow(source,SW_SHOWMINNOACTIVE);
    pump(120);
    if (!IsIconic(source) || IsWindowVisible(pane)) return false;
    ShowWindow(source,SW_SHOWNOACTIVATE);
    pump(520);
    if (!aligned()) return false;
    SetWindowPos(source,HWND_NOTOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
    pump(120);
    if (GetWindowLongPtrW(pane,GWL_EXSTYLE)&WS_EX_TOPMOST) return false;
    if (!viewer.setOverPlayer(false)) return false;
    pump(680);
    auto separate = viewer.testHandle();
    if ((GetWindowLongPtrW(separate,GWL_EXSTYLE)&passive) || !centerClick(separate,source,true)) return false;
    // A detached Firefox copy must not restart the enter/leave cycle.
    SendMessageW(separate,WM_MOUSEMOVE,MK_CONTROL | MK_SHIFT,MAKELPARAM(230,180));
    MSG move{};
    while (PeekMessageW(&move,source,WM_MOUSEMOVE,WM_MOUSEMOVE,PM_REMOVE))
        if (move.wParam == (MK_CONTROL | MK_SHIFT)) return false;
    std::cout << "PASS Over player hit tests, delay, foreground popup, resize, disable, minimize and mode switch\n";
    return true;
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::thread([] {
        Sleep(30000);
        std::cerr << "Timed out waiting for Windows Graphics Capture.\n";
        ExitProcess(10);
    }).detach();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    WNDCLASSW cls{};
    cls.lpszClassName = L"Nouva.SyntheticSource";
    cls.style = CS_DBLCLKS;
    cls.lpfnWndProc = testWindow;
    cls.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&cls);
    auto makeSource = [&] {
        return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName,
            L"Nouva capture check", WS_POPUP | WS_VISIBLE, 30, 40, 480, 240,
            nullptr, nullptr, cls.hInstance, nullptr);
    };
    HWND source = makeSource();
    if (!source) return 1;
    Viewer viewer;
    auto pump = [&](int duration) {
        auto end = clockNow() + duration * ms;
        while (clockNow() < end) {
            if (source) InvalidateRect(source, nullptr, FALSE);
            MSG msg{};
            for (int i = 0; i < 100 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(8);
        }
    };
    if (!viewer.start(source, 180)) {
        std::wcerr << viewer.status() << L'\n';
        return 2;
    }
    if (!viewerShape(viewer.testHandle(),false)) return 11;
    auto firstPane = viewer.testHandle();
    RECT outer{0,0,704,500};
    if (!AdjustWindowRectExForDpi(&outer,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForWindow(firstPane))) return 29;
    SetWindowPos(firstPane,HWND_TOP,32,40,outer.right-outer.left,outer.bottom-outer.top,SWP_NOACTIVATE);
    if (!centerClick(firstPane,source,false)) return 23;
    pump(1300);
    auto first = viewer.presented();
    std::wcerr << L"Viewer: " << viewer.status() << L", frames " << first << L", age "
               << viewer.frameAgeMs() << L" ms\n";
    if (first < 4 || viewer.frameAgeMs() < 180 || viewer.frameAgeMs() > 330) return 3;
    auto firstBar = viewer.testBarFraction();
    if (std::abs(firstBar - 60./480) > .018) {
        std::cerr << "Unexpected content in first delayed frame: " << firstBar << '\n'; return 6;
    }
    if (!checkPointer(viewer,source)) return 24;
    // An old picture cannot drive a newly resized source, even before the
    // first new frame arrives. A delay change also invalidates hit testing.
    SetWindowPos(source, nullptr, 0, 0, 600, 340, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (!centerClick(firstPane,source,false)) return 25;
    viewer.setDelay(470);
    pump(1400);
    std::wcerr << L"Resized: " << viewer.status() << L", frames " << viewer.presented()
               << L", age " << viewer.frameAgeMs() << L" ms\n";
    if (viewer.presented() <= first + 2 || viewer.frameAgeMs() < 470 || viewer.frameAgeMs() > 630) return 4;
    auto large = viewer.testBarFraction();
    if (std::abs(large - 60./600) > .018) {
        std::cerr << "Unexpected content after resize: " << large << '\n'; return 7;
    }
    if (!centerClick(firstPane,source,true)) return 27;
    viewer.setDelay(0);
    if (!centerClick(firstPane,source,false)) return 26;
    pump(550);
    if (!viewer.open() || viewer.frameAgeMs() > 150 || viewer.presented() < first + 6) return 8;
    std::wcerr << L"Closing test source...\n";
    DestroyWindow(source);
    std::wcerr << L"Test source closed.\n";
    source = nullptr;
    pump(400);
    if (viewer.open()) return 5;
    std::cout << "PASS Windows Graphics Capture, synthetic bar pixels, 180/470/0 ms, resize and source close\n";

    // This is a local synthetic window class. The test never opens or captures a real browser.
    cls.lpszClassName = L"MozillaWindowClass";
    if (!RegisterClassW(&cls)) return 12;
    source = makeSource();
    if (!source || !viewer.start(source,180)) return 13;
    HWND pane = viewer.testHandle();
    if (!viewerShape(pane,true)) return 14;
    SetWindowPos(pane,HWND_TOP,12,12,725,461,SWP_NOACTIVATE);
    if (!viewerShape(pane,true)) return 15;
    pump(900);
    if (viewer.presented() < 4 || std::abs(viewer.testBarFraction()-60./480) > .018) return 16;
    if (!centerClick(pane,source,true)) return 28;
    // Check actual monitor geometry without flashing a full-screen window on the desktop.
    BOOL cloak = TRUE;
    if (FAILED(DwmSetWindowAttribute(pane,DWMWA_CLOAK,&cloak,sizeof cloak))) return 17;
    ShowWindow(pane,SW_MAXIMIZE);
    if (!IsZoomed(pane) || !viewerShape(pane,true)) return 21;
    ShowWindow(pane,SW_RESTORE);
    if (IsZoomed(pane) || !viewerShape(pane,true)) return 22;
    viewer.fullscreen();
    if (!(GetWindowLongPtrW(pane,GWL_STYLE) & WS_POPUP) || !viewerShape(pane,true)) return 18;
    viewer.fullscreen();
    if ((GetWindowLongPtrW(pane,GWL_STYLE) & WS_POPUP) || !viewerShape(pane,true)) return 19;
    if (!checkOverPlayer(viewer,source,pump)) return 30;
    if (!viewer.setOverPlayer(true)) return 31;
    pump(650);
    auto layer = viewer.testHandle();
    if (!IsWindowVisible(layer)) return 32;
    DestroyWindow(source);
    source = nullptr;
    pump(250);
    if (viewer.open() || IsWindow(layer)) return 33;
    cls.lpszClassName = L"Nouva.SyntheticSource";
    source = makeSource();
    if (!source || !viewer.start(source,0) || !viewerShape(viewer.testHandle(),false)) return 20;
    viewer.stop();
    DestroyWindow(source);
    std::cout << "PASS Mozilla viewer shape, resize, maximize, F11, restore and switch back to ordinary source\n";
    return 0;
}
