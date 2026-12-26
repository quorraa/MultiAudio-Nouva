#include "viewer.hpp"
#include "viewer_input.hpp"
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <deque>

namespace nouva {
namespace {
using winrt::com_ptr;
using winrt::check_hresult;
using namespace winrt::Windows::Graphics;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using D3Device = Direct3D11::IDirect3DDevice;
using Image = com_ptr<ID2D1Bitmap1>;
constexpr auto pixelFormat = DirectXPixelFormat::B8G8R8A8UIntNormalized;
constexpr UINT sourceClosed = WM_APP + 17;
constexpr auto videoClass = L"Nouva.Video.Viewer";
constexpr auto swapFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

struct Picture {
    Time at{};
    Image image;
};

struct Choice {
    HWND hwnd;
    DWORD pid;
    wstring text;
};

bool isMozillaWindow(HWND hwnd) {
    wchar_t name[64]{};
    return GetClassNameW(hwnd, name, int(std::size(name))) && wcscmp(name, L"MozillaWindowClass") == 0;
}

BOOL CALLBACK collectWindow(HWND hwnd, LPARAM user) {
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() || !IsWindowVisible(hwnd) || IsIconic(hwnd) ||
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return TRUE;
    wchar_t title[160]{};
    if (GetWindowTextW(hwnd, title, int(std::size(title))) == 0) return TRUE;
    wstring text;
    for (auto p = title; *p && text.size() < 80; ++p) {
        if (*p == L'&') text += L'&';
        text += *p;
    }
    reinterpret_cast<std::vector<Choice>*>(user)->push_back({hwnd, pid, std::move(text)});
    return TRUE;
}
}

struct Viewer::Impl {
    Viewer& host;
    HWND window{}, source{};
    DWORD sourcePid{};
    ViewerInput input;
    bool full = false, closing = false;
    bool mozillaSource = false, settingRegion = false;
    bool overPlayer = false;
    RECT overlayImage{};
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    int requested = 0, shown = 0, age = 0, historyMs = -1;
    int width = 0, height = 0;
    Time nextCapture = 0, lastTitle = 0, lastArrival = 0, openedAt = 0;
    wstring notice;
    com_ptr<ID3D11Device> d3;
    com_ptr<IDXGIAdapter3> memoryAdapter;
    uint64_t allocationLimit = maxOverlayHistoryBytes;
    uint64_t historyBytes = 0;
    com_ptr<IDXGISwapChain1> swap;
    com_ptr<ID2D1DeviceContext> painter;
    Image screen;
    D3Device device{nullptr};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    winrt::event_token closedToken{};
    SizeInt32 size{};
    FrameBudget limits{};
    std::deque<Picture> frames;
    std::vector<Image> reusable;
    Image current;

    explicit Impl(Viewer& viewer) : host(viewer) {}
    ~Impl() { close(); }

    void clear() {
        if (overPlayer && window && IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
        input.invalidate();
        frames.clear();
        reusable.clear();
        current = nullptr;
        nextCapture = 0;
    }

    void close() noexcept {
        if (closing) return;
        closing = true;
        if (window) KillTimer(window, 1);
        try { if (item && closedToken.value) item.Closed(closedToken); } catch (...) {}
        closedToken = {};
        try { if (session) session.Close(); } catch (...) {}
        try { if (pool) pool.Close(); } catch (...) {}
        clear();
        input = {};
        session = nullptr;
        pool = nullptr;
        item = nullptr;
        if (painter) painter->SetTarget(nullptr);
        screen = nullptr;
        painter = nullptr;
        swap = nullptr;
        device = nullptr;
        memoryAdapter = nullptr;
        allocationLimit = maxOverlayHistoryBytes;
        d3 = nullptr;
        source = nullptr;
        full = false;
        mozillaSource = false;
        overPlayer = false;
        overlayImage = {};
        if (window) DestroyWindow(std::exchange(window, nullptr));
        closing = false;
    }

    void makeDevices() {
        auto create = [&](D3D_DRIVER_TYPE type) {
            d3 = nullptr;
            return D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                     nullptr, 0, D3D11_SDK_VERSION, d3.put(), nullptr, nullptr);
        };
        bool hardware = SUCCEEDED(create(D3D_DRIVER_TYPE_HARDWARE));
        if (!hardware) check_hresult(create(D3D_DRIVER_TYPE_WARP));
        auto dx = d3.as<IDXGIDevice>();
        com_ptr<::IInspectable> wrapped;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dx.get(), wrapped.put()));
        device = wrapped.as<D3Device>();

        com_ptr<ID2D1Factory1> factory2;
        check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory2.put()));
        com_ptr<ID2D1Device> device2;
        check_hresult(factory2->CreateDevice(dx.get(), device2.put()));
        check_hresult(device2->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, painter.put()));

        com_ptr<IDXGIAdapter> adapter;
        check_hresult(dx->GetAdapter(adapter.put()));
        if (overPlayer && hardware) memoryAdapter = adapter.try_as<IDXGIAdapter3>();
        com_ptr<IDXGIFactory2> factory;
        check_hresult(adapter->GetParent(IID_PPV_ARGS(factory.put())));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Format = swapFormat;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        check_hresult(factory->CreateSwapChainForHwnd(d3.get(), window, &desc, nullptr, nullptr, swap.put()));
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        resize();
    }

    void fitViewerCorners() noexcept {
        // Firefox suspends painting behind a fully opaque rectangle. Its
        // WinWindowOcclusionTracker skips nonrectangular windows. Round just
        // the viewer's outermost pixels, keeping normal input and task switching.
        if (!mozillaSource) return;
        RECT r{};
        if (!GetWindowRect(window, &r)) return;
        // Match the entire outer window, including the last row and column.
        auto region = CreateRoundRectRgn(0, 0, r.right-r.left+1, r.bottom-r.top+1, 4, 4);
        // Updating the region can synchronously send another size message.
        settingRegion = true;
        if (!region || !SetWindowRgn(window, region, TRUE)) {
            if (region) DeleteObject(region); // Windows takes ownership only on success.
            SetWindowRgn(window, nullptr, TRUE); // Never leave a stale, smaller clipping region.
        }
        settingRegion = false;
    }

    // A passive layer follows the source client at 1:1. Its mouse and keyboard
    // input belongs to Windows and the original player, including native hover,
    // capture, dragging and popup menus. Never redirect events from this window.
    bool placeOverPlayer() {
        RECT frame{}, client{}, visible{};
        POINT origin{};
        if (!input.frameBounds(size.Width,size.Height,frame) ||
            (GetWindowLongPtrW(source,GWL_EXSTYLE) & WS_EX_TRANSPARENT) ||
            !GetClientRect(source,&client) || !ClientToScreen(source,&origin)) return false;
        OffsetRect(&client,origin.x,origin.y);
        if (!IntersectRect(&visible,&client,&frame)) return false;
        overlayImage = frame;
        OffsetRect(&overlayImage,-visible.left,-visible.top);

        // Stay immediately above the selected window, below unrelated apps and
        // the player's own popup menus. Do not activate, own or move the source.
        constexpr UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        auto topmost = [](HWND h) { return (GetWindowLongPtrW(h,GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; };
        const bool pinned = topmost(source);
        if (topmost(window) != pinned &&
            !SetWindowPos(window,pinned ? HWND_TOPMOST : HWND_NOTOPMOST,0,0,0,0,
                          flags | SWP_NOMOVE | SWP_NOSIZE)) return false;
        HWND above = GetWindow(source,GW_HWNDPREV);
        RECT old{};
        if (above == window && IsWindowVisible(window) && GetWindowRect(window,&old) &&
            EqualRect(&old,&visible)) return true;
        UINT position = flags | SWP_SHOWWINDOW;
        if (above == window) position |= SWP_NOZORDER;
        else if (!above || (!pinned && topmost(above))) above = pinned ? HWND_TOPMOST : HWND_TOP;
        return SetWindowPos(window,above,visible.left,visible.top,visible.right-visible.left,
                            visible.bottom-visible.top,position) != FALSE;
    }

    void resize() {
        if (!swap || !window || settingRegion) return;
        input.invalidate();
        if (IsIconic(window)) return;
        RECT rect{};
        GetClientRect(window, &rect);
        width = std::max(1, int(rect.right));
        height = std::max(1, int(rect.bottom));
        painter->SetTarget(nullptr);
        screen = nullptr;
        check_hresult(swap->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
        com_ptr<IDXGISurface> buffer;
        check_hresult(swap->GetBuffer(0, IID_PPV_ARGS(buffer.put())));
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(swapFormat, D2D1_ALPHA_MODE_IGNORE));
        check_hresult(painter->CreateBitmapFromDxgiSurface(buffer.get(), &props, screen.put()));
        fitViewerCorners();
        present();
    }

    bool nativeSize() const {
        return limits.width == size.Width && limits.height == size.Height;
    }

    PictureArea drawScaled() {
        painter->SetTarget(screen.get());
        painter->BeginDraw();
        painter->Clear(D2D1::ColorF(0x101621));
        PictureArea picture;
        if (current) {
            auto s = current->GetSize();
            D2D1_RECT_F rect{};
            if (overPlayer) {
                // The nonclient frame may be outside the source client. Crop
                // it without moving any controls, even for downscaled history.
                rect = D2D1::RectF(float(overlayImage.left),float(overlayImage.top),
                                    float(overlayImage.right),float(overlayImage.bottom));
            } else {
                picture = PictureArea::fit(width,height,s.width,s.height,size.Width,size.Height);
                rect = D2D1::RectF(picture.left,picture.top,picture.right,picture.bottom);
            }
            painter->DrawBitmap(current.get(), &rect, 1, D2D1_INTERPOLATION_MODE_LINEAR);
        }
        check_hresult(painter->EndDraw());
        painter->SetTarget(nullptr);
        return picture;
    }

    void present() {
        if (!screen || (overPlayer && (!current || !IsWindowVisible(window)))) return;
        PictureArea picture;
        if (overPlayer && nativeSize()) {
            // Copy the visible client pixels verbatim, including when the
            // capture includes a title bar or border outside the layer.
            int x = -overlayImage.left, y = -overlayImage.top;
            if (x < 0 || y < 0 || x+width > size.Width || y+height > size.Height) return;
            D2D1_RECT_U crop{UINT(x),UINT(y),UINT(x+width),UINT(y+height)};
            check_hresult(screen->CopyFromBitmap(nullptr,current.get(),&crop));
        } else {
            picture = drawScaled();
        }
        // Never let a blocked or minimized display stall tray controls.
        auto hr = swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (hr != DXGI_ERROR_WAS_STILL_DRAWING) check_hresult(hr);
        if (hr == S_OK) input.picture = picture;
    }

    uint64_t historyAllowance() const {
        // Leave most of the process's local DXGI budget for other resources.
        // WARP and adapters without a usable reading keep the smaller budget.
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        uint64_t bytes = viewerHistoryBytes;
        if (memoryAdapter && SUCCEEDED(memoryAdapter->QueryVideoMemoryInfo(
                0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) && info.Budget) {
            auto remaining = info.Budget - std::min(info.Budget,info.CurrentUsage);
            bytes = std::max(minOverlayHistoryBytes,remaining / 4);
        }
        return std::min(bytes,allocationLimit);
    }

    void configure() {
        clear();
        notice = L"Buffering picture...";
        historyMs = pictureHistoryMs(requested);
        historyBytes = overPlayer ? historyAllowance() : viewerHistoryBytes;
        limits = overPlayer ? overlayBudget(size.Width,size.Height,historyMs,historyBytes)
                            : frameBudget(size.Width,size.Height,historyMs);
    }

    Image nextImage() {
        if (!reusable.empty()) {
            Image image = std::move(reusable.back());
            reusable.pop_back();
            return image;
        }
        if (int(frames.size()) + (current ? 1 : 0) >= limits.slots) {
            Image image = std::move(frames.front().image);
            frames.pop_front();
            return image;
        }
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                         D2D1::PixelFormat(swapFormat, D2D1_ALPHA_MODE_IGNORE));
        Image image;
        auto hr = painter->CreateBitmap(D2D1::SizeU(limits.width, limits.height),
                                        nullptr, 0, &props, image.put());
        if (hr == E_OUTOFMEMORY && overPlayer) {
            // A budget is an estimate. Bound retries to this capture session
            // and let the real player show through while rebuilding history.
            uint64_t planned = uint64_t(limits.width)*limits.height*4*limits.slots;
            if (planned > minOverlayHistoryBytes) {
                allocationLimit = std::max(minOverlayHistoryBytes,planned/2);
                configure();
                return nullptr;
            }
        }
        check_hresult(hr);
        return image;
    }

    void accept(Direct3D11CaptureFrame frame) {
        auto actual = frame.ContentSize();
        if (actual.Width < 1 || actual.Height < 1) return;
        if (actual.Width != size.Width || actual.Height != size.Height) {
            frame.Close();
            size = actual;
            configure();
            pool.Recreate(device, pixelFormat, 2, size);
            return;
        }
        // The capture timestamp and WASAPI clock share QPC's time base.
        auto stamp = frame.SystemRelativeTime().count();
        auto now = clockNow();
        if (stamp <= 0 || stamp > now + 10 * ms) stamp = now;
        lastArrival = now;
        // Accumulate deadlines instead of comparing only consecutive frames.
        // Small timestamp jitter at 60 Hz must not halve the accepted cadence.
        const Time period = sec / limits.fps;
        if (stamp + 2 * ms < nextCapture) return;
        nextCapture = stamp - nextCapture > period ? stamp + period : nextCapture + period;
        auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        com_ptr<IDXGISurface> surface;
        check_hresult(access->GetInterface(IID_PPV_ARGS(surface.put())));
        Image captured;
        auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                         D2D1::PixelFormat(swapFormat, D2D1_ALPHA_MODE_IGNORE));
        check_hresult(painter->CreateBitmapFromDxgiSurface(surface.get(), &props, captured.put()));
        auto target = nextImage();
        if (!target) return;
        if (nativeSize()) {
            // The frame pool may have padding outside ContentSize. Never
            // sample it or resample the contents on the way into history.
            D2D1_RECT_U content{0,0,UINT(size.Width),UINT(size.Height)};
            check_hresult(target->CopyFromBitmap(nullptr,captured.get(),&content));
        } else {
            painter->SetTarget(target.get());
            painter->BeginDraw();
            auto rect = D2D1::RectF(0, 0, float(limits.width), float(limits.height));
            auto content = D2D1::RectF(0, 0, float(size.Width), float(size.Height));
            painter->DrawBitmap(captured.get(), &rect, 1, D2D1_INTERPOLATION_MODE_LINEAR, &content);
            check_hresult(painter->EndDraw());
            painter->SetTarget(nullptr);
        }
        frames.push_back({stamp, std::move(target)});
    }

    void update() {
        DWORD pid{};
        if (!GetWindowThreadProcessId(source,&pid) || pid != sourcePid) {
            notice = L"Source window closed."; close(); return;
        }
        if (IsIconic(window)) return;
        for (int i = 0; i < 2; ++i) {
            auto frame = pool.TryGetNextFrame();
            if (!frame) break;
            accept(std::move(frame));
        }
        auto now = clockNow();
        size_t count = lastDue(frames, now - requested * ms);
        if (count) {
            for (size_t i = 1; i < count; ++i) {
                reusable.push_back(std::move(frames.front().image));
                frames.pop_front();
            }
            if (current) reusable.push_back(std::move(current));
            age = int((now - frames.front().at) / ms);
            current = std::move(frames.front().image);
            frames.pop_front();
        }
        const bool stalled = IsIconic(source) || (now - std::max(openedAt,lastArrival) > 3 * sec);
        bool display = current != nullptr;
        const bool reveal = overPlayer && !IsWindowVisible(window);
        if (overPlayer && (!display || stalled || !placeOverPlayer())) {
            if (!reveal) ShowWindow(window,SW_HIDE);
            display = false;
        }
        if (display && (count || reveal)) { present(); ++shown; }
        if (now - lastTitle > 300 * ms) {
            if (input.blocked) {
                notice = L"Clicks blocked. Use the source window.";
            } else if (overPlayer && current && !display) {
                notice = IsIconic(source) ? L"Restore the player to resume the delay." :
                         L"Showing the original while waiting for a picture.";
            } else if (stalled) {
                notice = mozillaSource ? L"Restore the browser and select the video tab." :
                                         L"Waiting for frames. Keep the source visible.";
            } else if (overPlayer && current) {
                notice = wstring(nativeSize() ? L"Native " : L"Scaled to ") +
                    std::to_wstring(limits.width) + L" × " + std::to_wstring(limits.height) +
                    L"    ·    Up to " + std::to_wstring(limits.fps) + L" fps";
            } else {
                notice = current ? L"Viewing at " + std::to_wstring(requested) + L" ms" : L"Buffering picture...";
            }
            if (!overPlayer) {
                auto caption = L"Nouva  /  " + notice;
                if (mozillaSource) caption += L"    ·    Use Over player for Firefox controls";
                else if (current && !stalled && !input.blocked) caption += L"    ·    Clicks go to source";
                caption += L"    ·    Shift + right-click for controls    ·    F11 full screen";
                SetWindowTextW(window, caption.c_str());
            }
            lastTitle = now;
        }
    }

    void toggleFull() {
        if (!window || overPlayer) return;
        if (!full) {
            GetWindowPlacement(window, &placement);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
            auto r = monitor.rcMonitor;
            SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        } else {
            SetWindowLongPtrW(window, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetWindowPlacement(window, &placement);
            SetWindowPos(window, nullptr, 0, 0, 0, 0,
                         SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE | SWP_FRAMECHANGED);
        }
        full = !full;
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) noexcept {
        Impl* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(self));
        }
        if (self && !self->closing) try {
            switch (message) {
                case sourceClosed: self->notice = L"Source closed."; self->close(); return 0;
                case WM_CLOSE: self->notice.clear(); self->close(); return 0;
                case WM_TIMER: if (self->session) self->update(); return 0;
                case WM_ERASEBKGND: return 1;
                case WM_SIZE: self->resize(); return 0;
                case WM_PAINT: {
                    PAINTSTRUCT paint{};
                    BeginPaint(hwnd,&paint);
                    EndPaint(hwnd,&paint);
                    // Present on a layered window can itself request a repaint.
                    // The capture timer drives that layer, including reappearance.
                    if (!self->overPlayer) self->present();
                    return 0;
                }
                case WM_MOUSEMOVE:
                case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
                case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
                case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
                    if (self->overPlayer) return 0;
                    // Firefox asks Windows for a leave event on each synthetic
                    // entry. In a detached copy the real pointer is elsewhere.
                    if (message == WM_MOUSEMOVE && self->mozillaSource && !self->input.pressed) return 0;
                    if (self->input.mouse(message,w,l) && self->host.showControls) self->host.showControls();
                    return 0;
                case WM_MOUSELEAVE: self->input.leave(); return 0;
                case WM_CAPTURECHANGED:
                    if (self->input.pressed || self->input.controls) self->input.cancel();
                    return 0;
                case WM_CANCELMODE: self->input.cancel(); break;
                case WM_KEYDOWN:
                    if (self->overPlayer) return 0;
                    if (w == VK_ESCAPE) {
                        if (self->full) self->toggleFull();
                        else { self->notice.clear(); self->close(); }
                        return 0;
                    }
                    if (w == VK_F11) { self->toggleFull(); return 0; }
                    if ((w == VK_LEFT || w == VK_RIGHT) && self->host.adjust) {
                        self->host.adjust((w == VK_LEFT ? -1 : 1) * (GetKeyState(VK_CONTROL) < 0 ? 1 : 10));
                        return 0;
                    }
            }
        } catch (...) {
            self->notice = L"Video stopped. " + errorText(winrt::to_hresult());
            self->close();
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    bool start(HWND selected, int delay, bool attach) {
        close();
        try {
            if (!GraphicsCaptureSession::IsSupported()) {
                notice = L"Window capture isn't available on this PC.";
                return false;
            }
            auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
            check_hresult(factory->CreateForWindow(selected, winrt::guid_of<IGraphicsCaptureItem>(),
                                                   winrt::put_abi(item)));
            source = selected;
            if (!GetWindowThreadProcessId(source,&sourcePid)) winrt::throw_last_error();
            mozillaSource = isMozillaWindow(source);
            overPlayer = attach;
            size = item.Size();
            if (size.Width <= 0 || size.Height <= 0) winrt::throw_hresult(E_INVALIDARG);
            openedAt = clockNow();
            shown = age = 0;
            lastArrival = lastTitle = 0;
            requested = std::clamp(delay, 0, maxVideoMs);

            WNDCLASSEXW cls{sizeof cls};
            cls.hInstance = GetModuleHandleW(nullptr);
            cls.lpszClassName = videoClass;
            cls.lpfnWndProc = proc;
            cls.style = CS_DBLCLKS;
            cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            cls.hIcon = LoadIconW(cls.hInstance, MAKEINTRESOURCEW(1));
            RegisterClassExW(&cls);
            constexpr DWORD passive = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT;
            window = CreateWindowExW(overPlayer ? passive : 0, videoClass, L"Nouva  /  Delayed picture",
                        overPlayer ? WS_POPUP : WS_OVERLAPPEDWINDOW, overPlayer ? 0 : CW_USEDEFAULT,
                        overPlayer ? 0 : CW_USEDEFAULT,overPlayer ? size.Width : 960,overPlayer ? size.Height : 580,
                        nullptr, nullptr, cls.hInstance, this);
            if (!window) winrt::throw_last_error();
            if (overPlayer && !SetLayeredWindowAttributes(window,0,255,LWA_ALPHA)) winrt::throw_last_error();
            input.pane = window;
            input.source = source;
            input.pid = sourcePid;
            makeDevices();
            pool = Direct3D11CaptureFramePool::CreateFreeThreaded(device, pixelFormat, 2, size);
            configure();
            session = pool.CreateCaptureSession(item);
            // Only the live system cursor should be visible above the player.
            if (overPlayer) session.IsCursorCaptureEnabled(false);
            closedToken = item.Closed([h = window](auto&&, auto&&) { PostMessageW(h, sourceClosed, 0, 0); });
            session.StartCapture();
            if (!SetTimer(window, 1, 10, nullptr)) winrt::throw_last_error();
            if (!overPlayer) ShowWindow(window, SW_SHOWNORMAL);
            return true;
        } catch (...) {
            notice = L"Capture unavailable. " + errorText(winrt::to_hresult());
            close();
            return false;
        }
    }
};

Viewer::Viewer() : impl(std::make_unique<Impl>(*this)) {}
Viewer::~Viewer() = default;
bool Viewer::start(HWND window, int delay, bool overPlayer) { return impl->start(window,delay,overPlayer); }

bool Viewer::setOverPlayer(bool enabled) {
    if (!open() || enabled == impl->overPlayer) return true;
    if (!impl->input.owns(impl->source)) { stop(); return false; }
    return start(impl->source,impl->requested,enabled);
}

bool Viewer::choose(HWND owner, POINT where, int delay, bool overPlayer) {
    std::vector<Choice> windows;
    EnumWindows(collectWindow, LPARAM(&windows));
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, windows.empty() ?
        L"No visible windows. Restore the source first." : L"Share one window locally");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < windows.size(); ++i)
        AppendMenuW(menu, MF_STRING, UINT_PTR(i + 1), windows[i].text.c_str());
    UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN,
                                   where.x, where.y, 0, owner, nullptr);
    DestroyMenu(menu);
    if (!selected || selected > windows.size()) return false;
    const auto& choice = windows[selected-1];
    DWORD pid{};
    if (!GetWindowThreadProcessId(choice.hwnd,&pid) || pid != choice.pid) {
        impl->notice = L"That window closed. Choose another window.";
        return false;
    }
    if (!start(choice.hwnd,delay,overPlayer)) return false;
    if (overPlayer) show();
    return true;
}

void Viewer::stop() { impl->close(); impl->notice.clear(); }
void Viewer::setDelay(int delay) {
    impl->requested = std::clamp(delay, 0, maxVideoMs);
    if (open() && (delay > impl->historyMs || delay + 250 < impl->historyMs)) impl->configure();
}
bool Viewer::open() const { return impl->window != nullptr; }
void Viewer::show() {
    if (open()) {
        HWND target = impl->overPlayer ? impl->source : impl->window;
        if (impl->overPlayer && !impl->input.owns(target)) return;
        if (IsIconic(target)) {
            if (impl->overPlayer) ShowWindowAsync(target,SW_RESTORE);
            else ShowWindow(target,SW_RESTORE);
        }
        SetForegroundWindow(target);
    }
}
void Viewer::fullscreen() { impl->toggleFull(); }
wstring Viewer::status() const { return impl->notice; }
int Viewer::presented() const { return impl->shown; }
int Viewer::frameAgeMs() const { return impl->age; }
#ifdef NOUVA_VIEWER_TEST
HWND Viewer::testHandle() const { return impl->window; }
uint64_t Viewer::testHistoryBytes() const { return impl->historyBytes; }
void Viewer::testLimitHistory(uint64_t bytes) {
    impl->allocationLimit = std::clamp(bytes,minOverlayHistoryBytes,maxOverlayHistoryBytes);
    impl->configure();
}

SIZE Viewer::testHistorySize() const {
    if (!impl->current) return {};
    auto s = impl->current->GetPixelSize();
    return {LONG(s.width),LONG(s.height)};
}

static std::vector<uint32_t> readPixels(ID2D1DeviceContext* painter, ID2D1Bitmap1* image, D2D1_RECT_U src) {
    UINT w = src.right - src.left, h = src.bottom - src.top;
    auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                       D2D1::PixelFormat(swapFormat,D2D1_ALPHA_MODE_IGNORE));
    Image sample;
    check_hresult(painter->CreateBitmap({w,h},nullptr,0,&props,sample.put()));
    check_hresult(sample->CopyFromBitmap(nullptr,image,&src));
    std::vector<uint32_t> pixels(size_t(w)*h);
    D2D1_MAPPED_RECT mapped{};
    check_hresult(sample->Map(D2D1_MAP_OPTIONS_READ,&mapped));
    for (UINT y = 0; y < h; ++y)
        memcpy(pixels.data()+size_t(y)*w,mapped.bits+size_t(y)*mapped.pitch,w*4);
    check_hresult(sample->Unmap());
    return pixels;
}

// Inspect the synthetic layer's flip buffer only. The desktop and unrelated
// windows are never sampled. The test pattern is identical in both buffers.
std::vector<uint32_t> Viewer::testOutputPatch(RECT rect) const {
    if (!impl->screen || !impl->current) return {};
    return readPixels(impl->painter.get(),impl->screen.get(),
                      {UINT(rect.left),UINT(rect.top),UINT(rect.right),UINT(rect.bottom)});
}

// The integration test owns the generated source. Read one scanline from
// the selected frame, after GPU scaling and the presentation deadline.
double Viewer::testBarFraction() const {
    if (!impl->current) return -1;
    auto size = impl->current->GetPixelSize();
    auto row = readPixels(impl->painter.get(),impl->current.get(),{0,size.height/2,size.width,size.height/2+1});
    unsigned pixels = 0;
    for (auto p : row)
        if ((p&255) > 140 && ((p>>8)&255) < 110 && ((p>>16)&255) < 90) ++pixels;
    return double(pixels) / size.width;
}
#endif
}
