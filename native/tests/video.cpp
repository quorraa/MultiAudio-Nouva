#include "viewer.hpp"
#include <dwmapi.h>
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

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::thread([] {
        Sleep(20000);
        std::cerr << "Timed out waiting for Windows Graphics Capture.\n";
        ExitProcess(10);
    }).detach();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    WNDCLASSW cls{};
    cls.lpszClassName = L"Nouva.SyntheticSource";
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
    pump(1300);
    auto first = viewer.presented();
    std::wcerr << L"Viewer: " << viewer.status() << L", frames " << first << L", age "
               << viewer.frameAgeMs() << L" ms\n";
    if (first < 4 || viewer.frameAgeMs() < 180 || viewer.frameAgeMs() > 330) return 3;
    auto firstBar = viewer.testBarFraction();
    if (std::abs(firstBar - 60./480) > .018) {
        std::cerr << "Unexpected content in first delayed frame: " << firstBar << '\n'; return 6;
    }
    viewer.setDelay(470);
    SetWindowPos(source, nullptr, 0, 0, 600, 340, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(1400);
    std::wcerr << L"Resized: " << viewer.status() << L", frames " << viewer.presented()
               << L", age " << viewer.frameAgeMs() << L" ms\n";
    if (viewer.presented() <= first + 2 || viewer.frameAgeMs() < 470 || viewer.frameAgeMs() > 630) return 4;
    auto large = viewer.testBarFraction();
    if (std::abs(large - 60./600) > .018) {
        std::cerr << "Unexpected content after resize: " << large << '\n'; return 7;
    }
    viewer.setDelay(0);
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
    viewer.stop();
    DestroyWindow(source);
    cls.lpszClassName = L"Nouva.SyntheticSource";
    source = makeSource();
    if (!source || !viewer.start(source,0) || !viewerShape(viewer.testHandle(),false)) return 20;
    viewer.stop();
    DestroyWindow(source);
    std::cout << "PASS Mozilla viewer shape, resize, maximize, F11, restore and switch back to ordinary source\n";
    return 0;
}
