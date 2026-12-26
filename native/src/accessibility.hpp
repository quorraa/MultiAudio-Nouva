#pragma once
#include "surface.hpp"
#include <oleacc.h>
#include <functional>

namespace nouva::ui {
// MSAA simple children mirror the same visible regions the mouse and keyboard
// use. Calls are marshaled back to the widget STA. Screen readers may hold
// references after WM_DESTROY, so detach the UI before its storage is released.
class Accessible final : public IAccessible {
    LONG references = 1;
    HWND hwnd;
    Ui* ui;
    winrt::com_ptr<ITypeInfo> info;
    std::function<void(Key,int)> activate;

    static HRESULT string(BSTR* out, const wchar_t* s) {
        if (!out) return E_POINTER;
        *out = s ? SysAllocString(s) : nullptr;
        return !s ? S_FALSE : *out ? S_OK : E_OUTOFMEMORY;
    }
    static HRESULT integer(VARIANT* out, long n) {
        if (!out) return E_POINTER;
        VariantInit(out);
        out->vt = VT_I4;
        out->lVal = n;
        return S_OK;
    }
    bool valid(VARIANT child) const {
        return ui && child.vt == VT_I4 && child.lVal >= 0 && size_t(child.lVal) <= ui->controls.size();
    }
    const Control* item(VARIANT child) const {
        return valid(child) && child.lVal > 0 ? &ui->controls[child.lVal-1] : nullptr;
    }
    long index(const Control* c) const { return c ? long(c - ui->controls.data()) + 1 : 0; }
    static long role(const Control* c) {
        if (!c) return ROLE_SYSTEM_CLIENT;
        if (c->slider()) return ROLE_SYSTEM_SLIDER;
        switch (c->key.action) {
            case Action::Tab: return ROLE_SYSTEM_PAGETAB;
            case Action::Source: case Action::Route: case Action::Mic: case Action::LiveSync:
            case Action::More: case Action::Add: case Action::SetupSource: return ROLE_SYSTEM_BUTTONMENU;
            case Action::Mute: case Action::Solo: case Action::Dim:
            case Action::Tick: case Action::Pin: case Action::SetupSpeaker: return ROLE_SYSTEM_CHECKBUTTON;
            case Action::Profile: case Action::VideoMode: case Action::ViewerMode:
            case Action::SetupMode: return ROLE_SYSTEM_RADIOBUTTON;
            default: return ROLE_SYSTEM_PUSHBUTTON;
        }
    }
    HRESULT dispatch(Key k, int value) {
        try { activate(k,value); return S_OK; }
        catch (...) { return winrt::to_hresult(); }
    }
public:
    Accessible(HWND w, Ui& data, std::function<void(Key,int)> action)
        : hwnd(w), ui(&data), activate(std::move(action)) {
        winrt::com_ptr<ITypeLib> lib;
        if (SUCCEEDED(LoadRegTypeLib(LIBID_Accessibility,1,1,LOCALE_USER_DEFAULT,lib.put())))
            lib->GetTypeInfoOfGuid(IID_IAccessible,info.put());
    }
    void detach() { ui = nullptr; hwnd = nullptr; activate = {}; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IAccessible && id != IID_IDispatch) return E_NOINTERFACE;
        *out = static_cast<IAccessible*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references); }
    ULONG STDMETHODCALLTYPE Release() override {
        auto left = InterlockedDecrement(&references);
        if (left == 0) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* n) override {
        if (!n) return E_POINTER;
        *n = info ? 1 : 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT i, LCID, ITypeInfo** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (i || !info) return DISP_E_BADINDEX;
        info.copy_to(out);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR* names, UINT n, LCID, DISPID* ids) override {
        return info ? DispGetIDsOfNames(info.get(),names,n,ids) : DISP_E_UNKNOWNNAME;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID member, REFIID, LCID, WORD flags, DISPPARAMS* params,
                                     VARIANT* result, EXCEPINFO* error, UINT* arg) override {
        return info ? DispInvoke(static_cast<IAccessible*>(this),info.get(),member,flags,params,result,error,arg)
                    : DISP_E_MEMBERNOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE get_accParent(IDispatch** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return hwnd ? AccessibleObjectFromWindow(hwnd,OBJID_WINDOW,IID_IDispatch,reinterpret_cast<void**>(out))
                    : CO_E_OBJNOTCONNECTED;
    }
    HRESULT STDMETHODCALLTYPE get_accChildCount(long* out) override {
        if (!out) return E_POINTER;
        *out = ui ? long(ui->controls.size()) : 0;
        return ui ? S_OK : CO_E_OBJNOTCONNECTED;
    }
    HRESULT STDMETHODCALLTYPE get_accChild(VARIANT v, IDispatch** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return item(v) ? S_FALSE : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE get_accName(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        auto c = item(v);
        return string(out,c ? c->name.c_str() : L"MultiAudio Nouva");
    }
    HRESULT STDMETHODCALLTYPE get_accValue(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        auto c = item(v);
        if (!c) {
            try { return string(out,ui->stateText().c_str()); }
            catch (...) { return winrt::to_hresult(); }
        }
        if (c->value < 0) return string(out,nullptr);
        wchar_t text[40]{};
        swprintf_s(text,c->maximum == 100 ? L"%d%%" : L"%d ms",c->value);
        return string(out,text);
    }
    HRESULT STDMETHODCALLTYPE get_accDescription(VARIANT v, BSTR* out) override {
        if (!valid(v)) return E_INVALIDARG;
        auto child = item(v);
        if (ui->setup.active && (!child || child->key.action == Action::SetupNext ||
            child->key.action == Action::SetupSource || (child->key.action == Action::SetupMode && child->pressed))) {
            try { return string(out,ui->setup.instructions(ui->snapshot.devices).c_str()); }
            catch (...) { return winrt::to_hresult(); }
        }
        if (child && child->key.action == Action::ViewerMode && child->pressed && !ui->videoStatus.empty())
            return string(out,ui->videoStatus.c_str());
        if (child) return string(out,child->slider() ? L"Use arrows to adjust or Enter for an exact value." : nullptr);
        return string(out,!ui->saveError.empty() ? ui->saveError.c_str() :
                          !ui->notice.empty() ? ui->notice.c_str() : L"Press F1 for keyboard shortcuts.");
    }
    HRESULT STDMETHODCALLTYPE get_accRole(VARIANT v, VARIANT* out) override {
        return valid(v) ? integer(out,role(item(v))) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE get_accState(VARIANT v, VARIANT* out) override {
        if (!valid(v)) return E_INVALIDARG;
        auto c = item(v);
        long flags = !c || c->enabled ? STATE_SYSTEM_FOCUSABLE : STATE_SYSTEM_UNAVAILABLE;
        if (!IsWindowVisible(hwnd)) flags |= STATE_SYSTEM_INVISIBLE;
        if (GetFocus() == hwnd && c == ui->control(ui->focus)) flags |= STATE_SYSTEM_FOCUSED;
        if (c && c->pressed) {
            auto r = role(c);
            flags |= r == ROLE_SYSTEM_PAGETAB ? STATE_SYSTEM_SELECTED :
                     r == ROLE_SYSTEM_CHECKBUTTON || r == ROLE_SYSTEM_RADIOBUTTON ? STATE_SYSTEM_CHECKED :
                     STATE_SYSTEM_PRESSED;
        }
        return integer(out,flags);
    }
    HRESULT STDMETHODCALLTYPE get_accHelp(VARIANT, BSTR* out) override { return string(out,nullptr); }
    HRESULT STDMETHODCALLTYPE get_accHelpTopic(BSTR* out, VARIANT, long* topic) override {
        if (topic) *topic = -1;
        return string(out,nullptr);
    }
    HRESULT STDMETHODCALLTYPE get_accKeyboardShortcut(VARIANT v, BSTR* out) override {
        auto c = item(v);
        if (!c) return string(out,nullptr);
        if (c->key.action == Action::Dim) return string(out,L"D");
        if (c->key.action == Action::Play) return string(out,L"Space");
        if (c->key.action == Action::Tab) {
            wchar_t text[20]{};
            swprintf_s(text,L"Ctrl+%d",c->key.arg+1);
            return string(out,text);
        }
        return string(out,nullptr);
    }
    HRESULT STDMETHODCALLTYPE get_accFocus(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        return ui && GetFocus() == hwnd ? integer(out,index(ui->control(ui->focus))) : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE get_accSelection(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        return S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE get_accDefaultAction(VARIANT v, BSTR* out) override {
        auto c = item(v);
        return string(out,c ? (c->value >= 0 ? L"Edit" : L"Press") : nullptr);
    }
    HRESULT STDMETHODCALLTYPE accSelect(long flags, VARIANT v) override {
        auto c = item(v);
        if (!c || !c->enabled || flags != SELFLAG_TAKEFOCUS) return E_INVALIDARG;
        ui->focus = c->key;
        SetFocus(hwnd);
        InvalidateRect(hwnd,nullptr,FALSE);
        NotifyWinEvent(EVENT_OBJECT_FOCUS,hwnd,OBJID_CLIENT,v.lVal);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE accLocation(long* x, long* y, long* w, long* h, VARIANT v) override {
        if (!x || !y || !w || !h) return E_POINTER;
        if (!valid(v)) return E_INVALIDARG;
        RECT r{};
        if (!GetWindowRect(hwnd,&r)) return E_FAIL;
        auto c = item(v);
        if (!c) { *x=r.left; *y=r.top; *w=r.right-r.left; *h=r.bottom-r.top; return S_OK; }
        float scale = (r.right-r.left)/float(ui->width());
        *x = r.left + std::lround(c->rect.x*scale);
        *y = r.top + std::lround(c->rect.y*scale);
        *w = std::lround(c->rect.w*scale);
        *h = std::lround(c->rect.h*scale);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE accNavigate(long direction, VARIANT start, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        if (!valid(start)) return E_INVALIDARG;
        long n = long(ui->controls.size()), i = start.lVal;
        if (direction == NAVDIR_FIRSTCHILD && !i && n) return integer(out,1);
        if (direction == NAVDIR_LASTCHILD && !i && n) return integer(out,n);
        if (direction == NAVDIR_NEXT && i && i < n) return integer(out,i+1);
        if (direction == NAVDIR_PREVIOUS && i > 1) return integer(out,i-1);
        return S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE accHitTest(long x, long y, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        POINT point{x,y};
        RECT r{};
        if (!ui || !GetClientRect(hwnd,&r) || !ScreenToClient(hwnd,&point) ||
            !PtInRect(&r,point) || !r.right) return S_FALSE;
        float factor = float(ui->width())/r.right;
        return integer(out,index(ui->hit(point.x*factor,point.y*factor)));
    }
    HRESULT STDMETHODCALLTYPE accDoDefaultAction(VARIANT v) override {
        auto c = item(v);
        if (!c || !c->enabled) return E_INVALIDARG;
        return dispatch(c->key,-1);
    }
    HRESULT STDMETHODCALLTYPE put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_accValue(VARIANT v, BSTR value) override {
        auto c = item(v);
        if (!c || !c->enabled || c->value < 0 || !value || !*value) return E_INVALIDARG;
        wchar_t* end{};
        auto n = std::wcstol(value,&end,10);
        if (end == value || (*end && wcscmp(end,c->maximum == 100 ? L"%" : L" ms")) ||
            n < 0 || n > c->maximum) return E_INVALIDARG;
        return dispatch(c->key,int(n));
    }
};
}
