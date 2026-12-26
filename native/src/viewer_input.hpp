#pragma once
#include "platform.hpp"
#include <dwmapi.h>
#include <windowsx.h>

namespace nouva {

// Draw the buffered texture at its actual aspect ratio. Map back to the
// original capture pixels, which can be much larger than the texture.
struct PictureArea {
    float left{}, top{}, right{}, bottom{};
    int sourceWidth{}, sourceHeight{};

    static PictureArea fit(int width, int height, float textureWidth, float textureHeight,
                           int sourceWidth, int sourceHeight) {
        if (width <= 0 || height <= 0 || textureWidth <= 0 || textureHeight <= 0) return {};
        float scale = std::min(width / textureWidth, height / textureHeight);
        float x = (width - scale * textureWidth) / 2, y = (height - scale * textureHeight) / 2;
        return {x,y,width-x,height-y,sourceWidth,sourceHeight};
    }

    bool map(POINT& p, bool dragging = false) const {
        if (sourceWidth <= 0 || sourceHeight <= 0 || right <= left || bottom <= top) return false;
        // Test pixel centers. A drag can finish outside the picture.
        double x = p.x + .5, y = p.y + .5;
        if (!dragging && (x < left || x >= right || y < top || y >= bottom)) return false;
        auto axis = [](double v, float start, float end, int extent) {
            return LONG(std::clamp(std::floor((v-start)*extent/(end-start)), -32768., 32767.));
        };
        p = {axis(x,left,right,sourceWidth),axis(y,top,bottom,sourceHeight)};
        return true;
    }
};

// Route normal client mouse messages only within the selected source tree.
// Never move the system pointer or click whatever happens to be behind Nouva.
struct ViewerInput {
    HWND pane{}, source{};
    DWORD pid{};
    PictureArea picture;
    HWND hover{}, pressed{};
    WPARAM buttons{};
    bool controls = false, blocked = false;

    bool owns(HWND target) const {
        DWORD owner{};
        return target && GetWindowThreadProcessId(target,&owner) && owner == pid &&
               (target == source || IsChild(source,target));
    }

    void leave() {
        if (owns(hover)) PostMessageW(hover,WM_MOUSELEAVE,0,0);
        hover = nullptr;
    }

    void release() {
        const bool captured = pressed || controls;
        pressed = nullptr;
        buttons = 0;
        controls = false;
        if (captured && pane && GetCapture() == pane) ReleaseCapture();
    }

    void cancel() {
        if (owns(pressed)) PostMessageW(pressed,WM_CANCELMODE,0,0);
        leave();
        release();
    }

    void invalidate() {
        picture = {};
        cancel();
    }

    // Windows Graphics Capture normally uses the visible DWM frame. A popup
    // or a borderless player can match the window or client bounds instead.
    // If a pending resize no longer matches the picture, ignore new clicks.
    bool toDesktop(POINT& p) const {
        if (!owns(source) || !IsWindowVisible(source) || IsIconic(source) || !IsWindowEnabled(source)) return false;
        DWORD cloaked{};
        if (SUCCEEDED(DwmGetWindowAttribute(source,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) && cloaked) return false;
        RECT frame{};
        auto matches = [&] {
            return frame.right-frame.left == picture.sourceWidth && frame.bottom-frame.top == picture.sourceHeight;
        };
        if ((FAILED(DwmGetWindowAttribute(source,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof frame)) || !matches()) &&
            (!GetWindowRect(source,&frame) || !matches())) {
            POINT origin{};
            if (!GetClientRect(source,&frame) || !matches() || !ClientToScreen(source,&origin)) return false;
            frame.left = origin.x;
            frame.top = origin.y;
        }
        p.x += frame.left;
        p.y += frame.top;
        return true;
    }

    HWND destination(POINT& p) const {
        if (!picture.map(p,pressed != nullptr) || !toDesktop(p)) return nullptr;
        HWND target = pressed ? pressed : source;
        if (!owns(target) || !IsWindowVisible(target) || !IsWindowEnabled(target)) return nullptr;
        if (!ScreenToClient(target,&p)) return nullptr;
        if (pressed) return target;
        // Child coordinates are relative to the parent client, never its title bar.
        for (;;) {
            RECT client{};
            if (!GetClientRect(target,&client) || !PtInRect(&client,p)) return nullptr;
            auto child = ChildWindowFromPointEx(target,p,CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
            if (!child || child == target) return target;
            if (!owns(child) || !IsWindowEnabled(child)) return nullptr;
            if (!ClientToScreen(target,&p) || !ScreenToClient(child,&p)) return nullptr;
            target = child;
        }
    }

    // True requests Nouva's controls. Reserve the whole Shift+right gesture
    // so neither half can reach a source menu or an unrelated window.
    bool mouse(UINT message, WPARAM keys, LPARAM where) {
        bool move = message == WM_MOUSEMOVE;
        bool up = message == WM_LBUTTONUP || message == WM_MBUTTONUP || message == WM_RBUTTONUP;
        bool twice = message == WM_LBUTTONDBLCLK || message == WM_MBUTTONDBLCLK || message == WM_RBUTTONDBLCLK;
        WPARAM button = message <= WM_LBUTTONDBLCLK ? MK_LBUTTON :
                        message <= WM_RBUTTONDBLCLK ? MK_RBUTTON : MK_MBUTTON;
        if (controls) {
            if (message != WM_RBUTTONUP) return false;
            release();
            return true;
        }
        if (!move && !up && !pressed && button == MK_RBUTTON && (keys & MK_SHIFT)) {
            controls = true;
            SetCapture(pane);
            return false;
        }
        if (up && !(buttons & button)) return false;
        POINT point{GET_X_LPARAM(where),GET_Y_LPARAM(where)};
        HWND target = destination(point);
        if (!target) {
            cancel();
            return false;
        }
        if (target != hover && !pressed) {
            leave();
            hover = target;
            TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,pane,0};
            TrackMouseEvent(&track);
        }
        if (!move && !up) {
            if (twice && !(GetClassLongPtrW(target,GCL_STYLE) & CS_DBLCLKS))
                message -= WM_LBUTTONDBLCLK - WM_LBUTTONDOWN;
            if (!pressed) SetCapture(pane);
            pressed = target;
            buttons |= button;
        }
        if (up) buttons &= ~button;
        auto state = (keys & (MK_SHIFT | MK_CONTROL)) | buttons;
        auto at = MAKELPARAM(std::clamp(point.x,-32768L,32767L),std::clamp(point.y,-32768L,32767L));
        if (!PostMessageW(target,message,state,at)) {
            if (!move) blocked = true;
            cancel();
        } else if (!move) {
            blocked = false;
            if (!buttons) {
                RECT client{};
                if (!GetClientRect(target,&client) || !PtInRect(&client,point)) leave();
                release();
            }
        }
        return false;
    }
};
}
