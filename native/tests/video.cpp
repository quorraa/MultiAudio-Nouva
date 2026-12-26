#include "viewer.hpp"
#include <winrt/base.h>
#include <iostream>
#include <thread>
using namespace nouva;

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
    std::thread([] {
        Sleep(14000);
        std::cerr << "Timed out waiting for Windows Graphics Capture.\n";
        ExitProcess(10);
    }).detach();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    WNDCLASSW cls{};
    cls.lpszClassName = L"Nouva.SyntheticSource";
    cls.lpfnWndProc = testWindow;
    cls.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&cls);
    HWND source = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName,
        L"Nouva capture check", WS_POPUP | WS_VISIBLE, 30, 40, 480, 240,
        nullptr, nullptr, cls.hInstance, nullptr);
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
    pump(1300);
    auto first = viewer.presented();
    std::wcerr << L"Viewer: " << viewer.status() << L", frames " << first << L", age "
               << viewer.frameAgeMs() << L" ms\n";
    if (first < 4 || viewer.frameAgeMs() < 180 || viewer.frameAgeMs() > 330) return 3;
    auto small = viewer.testBarFraction();
    if (std::abs(small - 60./480) > .018) {
        std::cerr << "Unexpected content in first delayed frame: " << small << '\n'; return 6;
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
    return 0;
}
