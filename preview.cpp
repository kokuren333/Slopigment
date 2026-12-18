// SPDX-License-Identifier: Apache-2.0
#define NOMINMAX
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0a00
#include "product/shared/surface.hpp"
#include "product/gui/diagnostics.hpp"
#ifdef SLOPIGMENT_GENERATION_UI
#include "product/generation/generationui/diagnostic.hpp"
#endif
#include "product/codexlive/service.hpp"
#include <algorithm>
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <imm.h>
#include <array>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace studio = slopigment::studio;
namespace gui = studio::gui;
namespace input = studio::input;
using gui::Text;
using gui::View;
using gui::Rect;
std::unique_ptr<gui::App> app;

std::wstring wide(View s) {
    if (s.empty()) return {};
    auto data = reinterpret_cast<const char*>(s.data());
    const auto n = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,data,int(s.size()),nullptr,0);
    std::wstring out(n,0);
    if (n) MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,data,int(s.size()),out.data(),n);
    return out;
}
Text utf8(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    Text out(n,0);
    if (n) WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),
                               reinterpret_cast<char*>(out.data()),n,nullptr,nullptr);
    return out;
}

bool copy_text(HWND h, View text) {
    std::wstring s;
    for (auto c : wide(text)) { if (c == L'\n') s += L'\r'; s += c; }
    auto size = (s.size()+1)*sizeof(wchar_t);
    auto block = GlobalAlloc(GMEM_MOVEABLE,size);
    auto target = block ? GlobalLock(block) : nullptr;
    if (!target) { if (block) GlobalFree(block); return false; }
    std::memcpy(target,s.c_str(),size);
    GlobalUnlock(block);
    if (OpenClipboard(h)) {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,block)) block = nullptr;
        CloseClipboard();
    }
    if (block) GlobalFree(block);
    return !block;
}
Text paste_text(HWND h) {
    Text out;
    if (!OpenClipboard(h)) return out;
    if (auto block = GetClipboardData(CF_UNICODETEXT)) {
        if (auto data = static_cast<const wchar_t*>(GlobalLock(block))) {
            const auto size = std::min<std::size_t>(GlobalSize(block)/sizeof(wchar_t),32768);
            const auto end = std::find(data,data+size,L'\0');
            if (end != data+size) out = utf8({data,std::size_t(end-data)});
            GlobalUnlock(block);
        }
    }
    CloseClipboard();
    return out;
}

gui::Path pick_file(HWND h, gui::Format format, bool presets) {
    const bool reference = format == gui::Format::Reference;
    const bool open = format == gui::Format::Open || reference;
    const bool png = format == gui::Format::Png;
    const bool slpj = format == gui::Format::Slpj;
    wchar_t path[32768]{};
    if (!open) wcscpy_s(path,std::size(path),slpj ? L"Slopigment.slpj" : png ? L"Slopigment.png" : L"Slopigment.psd");
    OPENFILENAMEW f{};
    f.lStructSize = sizeof f;
    f.hwndOwner = h;
    f.lpstrFilter = reference ? L"参考画像 (PNG / JPEG)\0*.png;*.jpg;*.jpeg\0\0" :
                    open && presets ? L"原稿 / 画像 / プリセット\0*.slpj;*.png;*.psd;*.slpreset\0"
                           L"SLPJ (*.slpj)\0*.slpj\0PNG / PSD\0*.png;*.psd\0"
                           L"Slopigment プリセット (*.slpreset)\0*.slpreset\0\0" :
                    open ? L"SLPJ (*.slpj)\0*.slpj\0SLPJ / PNG / PSD\0*.slpj;*.png;*.psd\0PNG / PSD\0*.png;*.psd\0\0" :
                    slpj ? L"SLPJ (*.slpj)\0*.slpj\0\0" : png ? L"PNG (*.png)\0*.png\0\0" : L"PSD (*.psd)\0*.psd\0\0";
    f.lpstrFile = path;
    f.nMaxFile = 32768;
    f.lpstrDefExt = reference ? nullptr : (open || slpj) ? L"slpj" : png ? L"png" : L"psd";
    f.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NOTESTFILECREATE;
    if (open) {
        if (reference) f.Flags |= OFN_DONTADDTORECENT | OFN_NODEREFERENCELINKS;
        f.Flags |= OFN_FILEMUSTEXIST;
        return GetOpenFileNameW(&f) ? gui::Path(path) : gui::Path{};
    }
    return GetSaveFileNameW(&f) ? gui::Path(path) : gui::Path{};
}

RECT box(Rect r) { return {r.x,r.y,r.x+r.width,r.y+r.height}; }
struct Renderer {
    HDC dc{}, metrics{};
    std::array<HFONT,129> fonts{};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    int w{},h{};
    ~Renderer() {
        clear();
        for (auto font : fonts) if (font) DeleteObject(font);
        if (metrics) DeleteDC(metrics);
    }
    void clear() {
        if (dc && old) SelectObject(dc,old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        old = nullptr;
    }
    bool prepare(HDC target, int width, int height) {
        if (dc && w == width && h == height) return false;
        clear();
        w = width;
        h = height;
        dc = CreateCompatibleDC(target);
        bitmap = CreateCompatibleBitmap(target,w,h);
        if (!dc || !bitmap || !(old = SelectObject(dc,bitmap))) clear();
        return true;
    }
    HFONT typeface(int px) {
        px = std::clamp(px,1,int(fonts.size())-1);
        auto& font = fonts[std::size_t(px)];
        if (!font)
            font = CreateFontW(-px,0,0,0,500,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Yu Gothic UI");
        return font;
    }
    int measure(View text, int px) {
        if (!metrics) metrics = CreateCompatibleDC(nullptr);
        const auto s = wide(text);
        auto previous = SelectObject(metrics,typeface(px));
        SIZE extent{};
        GetTextExtentPoint32W(metrics,s.data(),int(s.size()),&extent);
        SelectObject(metrics,previous);
        return int(extent.cx);
    }
    void commands(HDC dst, std::span<const studio::surface::Draw> list, int em = 0, bool left = false) {
        auto brush = reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        using Op = studio::surface::Op;
        for (const auto& d : list) {
            const auto color = RGB(d.rgb>>16,(d.rgb>>8)&255,d.rgb&255);
            auto r = box(d.bounds);
            if (d.op == Op::Text) {
                SelectObject(dst,typeface(em ? em : d.bounds.height));
                SetTextColor(dst,color);
                const auto s = wide(d.text);
                // The measured run stores the em height, not the full GDI line.
                // Fit ascenders and descenders without changing its centre.
                if (!em) {
                    SIZE run{};
                    if (GetTextExtentPoint32W(dst,s.data(),int(s.size()),&run)) {
                        const LONG extra=std::max<LONG>(0,run.cy-(r.bottom-r.top));
                        r.top-=extra/2;
                        r.bottom+=extra-extra/2;
                    }
                }
                const UINT format = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                    (left ? DT_LEFT : DT_CENTER | DT_END_ELLIPSIS);
                DrawTextW(dst,s.c_str(),int(s.size()),&r,format);
            } else {
                SetDCBrushColor(dst,color);
                if (d.op == Op::Fill) FillRect(dst,&r,brush);
                else FrameRect(dst,&r,brush);
            }
        }
    }
    void draw(HDC dst, const gui::Frame& frame) {
        const auto saved = SaveDC(dst);
        SetBkMode(dst,TRANSPARENT);
        commands(dst,frame.background,app->layout().font);
        for (const auto& image : frame.images) {
            auto r = image.bounds;
            BITMAPINFO info{};
            auto& b = info.bmiHeader;
            b.biSize = sizeof b;
            b.biWidth = image.stride ? image.stride : r.width;
            b.biHeight = -r.height;
            b.biPlanes = 1;
            b.biBitCount = 32;
            SetDIBitsToDevice(dst,r.x,r.y,r.width,r.height,image.source_x,0,0,r.height,
                              image.pixels.data(),&info,DIB_RGB_COLORS);
        }
        const std::span<const studio::surface::Draw> list = frame.foreground;
        const auto centered = frame.left_px ? list.first(frame.left_from) : list;
        commands(dst,centered.first(frame.measured));
        commands(dst,centered.subspan(frame.measured),app->layout().font);
        if (frame.left_px) commands(dst,list.subspan(frame.left_from),frame.left_px,true);
        RestoreDC(dst,saved);
    }
    void paint(HWND window) {
        PAINTSTRUCT ps{};
        auto target = BeginPaint(window,&ps);
        RECT client{};
        GetClientRect(window,&client);
        const bool fresh = prepare(target,int(client.right),int(client.bottom));
        const auto damage = app->damage();
        draw(dc ? dc : target,app->paint(fresh || !dc));
        if (dc) {
            // The inspector and the ink can be far apart. Copy individually,
            // then restore any additional region exposed by the window system.
            auto blit = [&](RECT r) {
                BitBlt(target,r.left,r.top,r.right-r.left,r.bottom-r.top,dc,r.left,r.top,SRCCOPY);
            };
            if (!fresh) for (auto area : damage) if (area.visible()) {
                auto bounds = box(area);
                RECT r{};
                if (IntersectRect(&r,&bounds,&ps.rcPaint)) {
                    blit(r);
                    ExcludeClipRect(target,r.left,r.top,r.right,r.bottom);
                }
            }
            RECT remaining{};
            if (GetClipBox(target,&remaining) != NULLREGION) blit(remaining);
        }
        EndPaint(window,&ps);
    }
} renderer;

bool ime_enabled{};
wchar_t high_surrogate{};
void position_ime(HWND h) {
    if (ime_enabled != app->editing()) {
        ime_enabled = app->editing();
        high_surrogate = 0;
        ImmAssociateContextEx(h,nullptr,ime_enabled ? IACE_DEFAULT : 0);
    }
    const auto caret = app->caret();
    if (!ime_enabled || !caret.visible()) return;
    if (auto context = ImmGetContext(h)) {
        CANDIDATEFORM list{};
        list.dwStyle = CFS_EXCLUDE;
        list.ptCurrentPos = {caret.x,caret.y+caret.height};
        list.rcArea = box(caret);
        ImmSetCandidateWindow(context,&list);
        ImmReleaseContext(h,context);
    }
}
void composition(HWND h, LPARAM flags) {
    auto context = ImmGetContext(h);
    if (!context) return;
    auto read = [&](DWORD part) {
        const auto n = ImmGetCompositionStringW(context,part,nullptr,0);
        if (n <= 0 || n > 65536 || n%2) return Text{};
        std::wstring s(n/2,0);
        if (ImmGetCompositionStringW(context,part,s.data(),DWORD(n)) != n) return Text{};
        return utf8(s);
    };
    if (flags&GCS_RESULTSTR) app->commit(read(GCS_RESULTSTR));
    if (flags&GCS_COMPSTR) app->preedit(read(GCS_COMPSTR));
    if (!flags) app->end_composition();
    ImmReleaseContext(h,context);
}
void character(wchar_t c) {
    if (!app->editing() || app->composing() || c < 32 || c == 127) { high_surrogate = 0; return; }
    if (c >= 0xd800 && c <= 0xdbff) { high_surrogate = c; return; }
    const wchar_t pair[]{std::exchange(high_surrogate,wchar_t{}),c};
    app->text(utf8(pair[0] && c >= 0xdc00 && c <= 0xdfff ?
                   std::wstring_view(pair,2) : std::wstring_view(pair+1,1)));
}
gui::Key key(WPARAM w) {
    using K = gui::Key;
    switch (w) {
    case VK_TAB: return K::Tab; case VK_RETURN: return K::Enter;
    case VK_ESCAPE: return K::Escape; case VK_SPACE: return K::Space;
    case VK_BACK: return K::Back; case VK_DELETE: return K::Delete;
    case VK_LEFT: return K::Left; case VK_RIGHT: return K::Right;
    case VK_UP: return K::Up; case VK_DOWN: return K::Down;
    case VK_HOME: return K::Home; case VK_END: return K::End;
    case VK_PRIOR: return K::PageUp; case VK_NEXT: return K::PageDown;
    case VK_F6: return K::F6; case VK_F8: return K::F8; case VK_F10: return K::F10;
    case 'A': return K::A; case 'B': return K::B; case 'C': return K::C;
    case 'D': return K::D; case 'E': return K::E; case 'N': return K::N; case 'O': return K::O;
    case 'P': return K::P; case 'R': return K::R; case 'S': return K::S;
    case 'V': return K::V; case 'X': return K::X; case 'Y': return K::Y;
    case 'Z': return K::Z; default: return K::Other;
    }
}

bool pen(HWND h, UINT msg, UINT32 id) {
    POINTER_PEN_INFO latest{};
    if (!GetPointerPenInfo(id,&latest)) return false;
    const auto token = reinterpret_cast<UINT_PTR>(latest.pointerInfo.sourceDevice);
    POINT origin{};
    ClientToScreen(h,&origin);
    using A = input::Action;
    auto feed = [&](const POINTER_PEN_INFO& packet) {
        const auto& info = packet.pointerInfo;
        if (info.pointerId != id || info.sourceDevice != latest.pointerInfo.sourceDevice) return true;
        const bool contact = (info.pointerFlags&POINTER_FLAG_INCONTACT) != 0;
        const auto action = (info.pointerFlags&POINTER_FLAG_CANCELED) ? A::Cancel :
            msg == WM_POINTERUP ? A::Up : msg == WM_POINTERDOWN ? A::Down : A::Update;
        std::optional<unsigned> pressure;
        if (packet.penMask&PEN_MASK_PRESSURE) pressure = std::min<UINT32>(1024,packet.pressure);
        app->pointer({input::Source::Pen,id,action,int(info.ptPixelLocation.x-origin.x),
                      int(info.ptPixelLocation.y-origin.y),(info.pointerFlags&POINTER_FLAG_INRANGE)!=0,
                      contact,pressure},{token,1});
        return action != A::Cancel;
    };
    if (msg == WM_POINTERUPDATE && latest.pointerInfo.historyCount > 1) {
        static std::vector<POINTER_PEN_INFO> packets;
        UINT32 count = std::min<UINT32>(4096,latest.pointerInfo.historyCount);
        packets.resize(count);
        if (GetPointerPenInfoHistory(id,&count,packets.data()) && count && count <= packets.size()) {
            while (count && feed(packets[--count])) {}
            return true;
        }
    }
    feed(latest);
    return true;
}

void refresh(HWND h) {
    static bool handling{}, timer{};
    if (handling) return;
    handling = true;
    if (app->mouse_captured()) { if (GetCapture() != h) SetCapture(h); }
    else if (GetCapture() == h) ReleaseCapture();
    if (auto picker = app->picker()) app->picked(pick_file(h,*picker,app->dock()!=nullptr));
    const bool polling = app->poll(IsWindowVisible(h) && !IsIconic(h));
    position_ime(h);
    if (polling && !timer) {
        timer = SetTimer(h,1,75,nullptr) != 0;
        if (!timer) PostMessageW(h,WM_TIMER,1,0);
    } else if (!polling && timer) {
        KillTimer(h,1);
        timer = false;
    }
    if (app->exiting()) DestroyWindow(h);
    else for (auto r : app->damage()) if (r.visible()) {
        const auto client = box(r);
        InvalidateRect(h,&client,FALSE);
    }
    handling = false;
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (!app) return DefWindowProcW(h,msg,w,l);
    switch (msg) {
    case WM_GETMINMAXINFO: {
        const int dpi = int(GetDpiForWindow(h));
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize =
            {MulDiv(gui::App::minimum.width,dpi,96),MulDiv(gui::App::minimum.height,dpi,96)};
        return 0;
    }
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<RECT*>(l);
        SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER);
        break;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) app->resize({LOWORD(l),HIWORD(l),int(GetDpiForWindow(h))});
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: renderer.paint(h); return 0;
    case WM_TIMER:
        if (w != 1) return 0;
        break;
    case WM_POINTERDOWN: case WM_POINTERUPDATE: case WM_POINTERUP:
        if (!pen(h,msg,GET_POINTERID_WPARAM(w))) return DefWindowProcW(h,msg,w,l);
        break;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (!ScreenToClient(h,&pt)) return 0;
        static int remainder{};
        remainder += GET_WHEEL_DELTA_WPARAM(w);
        app->wheel(remainder/WHEEL_DELTA,int(pt.x),int(pt.y));
        remainder %= WHEEL_DELTA;
        break;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE: {
        using A = input::Action;
        if ((GetMessageExtraInfo()&0xffffff00) == 0xff515700) return 0;
        if (msg == WM_MOUSEMOVE) {
            TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,h,0};
            TrackMouseEvent(&leave);
        }
        app->pointer({input::Source::Mouse,0,msg == WM_LBUTTONDOWN ? A::Down :
                      msg == WM_LBUTTONUP ? A::Up : A::Update,GET_X_LPARAM(l),GET_Y_LPARAM(l),
                      true,(w&MK_LBUTTON)!=0});
        break;
    }
    case WM_MOUSELEAVE:
        if (!app->mouse_captured()) app->pointer({input::Source::Mouse,0,input::Action::Update,-1,-1});
        break;
    case WM_POINTERCAPTURECHANGED: app->capture_lost(GET_POINTERID_WPARAM(w)); break;
    case WM_CAPTURECHANGED: app->capture_lost(0); break;
    case WM_KILLFOCUS: case WM_CANCELMODE: high_surrogate = 0; app->focus_lost(); break;
    case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (w != VK_F10) return DefWindowProcW(h,msg,w,l);
        [[fallthrough]];
    case WM_KEYDOWN: case WM_KEYUP:
        app->key({key(w),(GetKeyState(VK_CONTROL)&0x8000)!=0,(GetKeyState(VK_SHIFT)&0x8000)!=0,
                  (l&(1LL<<30))!=0,msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN});
        break;
    case WM_CHAR: character(wchar_t(w)); break;
    case WM_IME_SETCONTEXT: return DefWindowProcW(h,msg,w,l&~LPARAM(ISC_SHOWUICOMPOSITIONWINDOW));
    case WM_IME_STARTCOMPOSITION: app->preedit({}); break;
    case WM_IME_COMPOSITION: composition(h,l); break;
    case WM_IME_ENDCOMPOSITION: app->end_composition(); break;
    case WM_IME_CHAR: return 0; // GCS_RESULTSTR already delivered the committed text
    case WM_CLOSE: app->close_requested(); break;
    case WM_DESTROY: KillTimer(h,1); PostQuitMessage(0); return 0;
    default: return DefWindowProcW(h,msg,w,l);
    }
    refresh(h);
    return 0;
}

int run(HWND h, std::wstring_view args) {
    RECT client{};
    GetClientRect(h,&client);
    app->resize({int(client.right),int(client.bottom),int(GetDpiForWindow(h))});
    if (args == L"--self-test" || args == L"--bench-stroke") {
        auto target = GetDC(h);
        renderer.prepare(target,int(client.right),int(client.bottom));
        ReleaseDC(h,target);
        if (!renderer.dc) return 17;
        if (args == L"--self-test") {
            if (const int failure = gui::self_test()) return failure;
            const auto paper = app->layout().paper;
            if (!app->workbench() || !app->assistant().studio() || !paper.visible()) return 75;
            const auto title_frame=app->paint(true);
            // The compact Workbench can legitimately hide its menu bar.
            if (app->layout().bar.visible() &&
                std::none_of(title_frame.foreground.begin(),title_frame.foreground.end(),
                    [](const auto& d){return d.text==u8"Slopigment";})) return 74;
            renderer.draw(renderer.dc,title_frame);
            if (GetPixel(renderer.dc,paper.x+paper.width/2,paper.y+paper.height/2) != RGB(255,255,255)) return 76;
            if (const int failure = gui::studio_self_test(*app)) return failure;
            SendMessageW(h,WM_KEYDOWN,VK_F8,0);
            for (auto c : std::wstring_view(L"線を確認")) SendMessageW(h,WM_CHAR,c,0);
            if (!app->editing() || app->input_text() != gui::bytes(u8"線を確認")) return 71;
            // With no model service even a deliberate confirmation stays local.
            app->key({gui::Key::Enter,true});
            if (app->page() != gui::Page::Prompt || app->poll() || app->running() || app->take_packet()) return 77;
            renderer.draw(renderer.dc,app->paint(true));
            if (GetPixel(renderer.dc,0,0) == CLR_INVALID) return 72;
            SendMessageW(h,WM_KEYDOWN,VK_ESCAPE,0);
            if (app->editing() || app->running()) return 73;
#ifdef SLOPIGMENT_GENERATION_UI
            if (!gui::probe::image_self_test(*app)) return 78;
            renderer.draw(renderer.dc,app->paint(true));
            const auto p=app->layout().paper;
            const int x=p.x+(959*p.width+p.width/2)/gui::App::width;
            const int y=p.y+(539*p.height+p.height/2)/gui::App::height;
            const auto pixel=GetPixel(renderer.dc,x,y);
            if (pixel==CLR_INVALID || GetRValue(pixel)!=255 || GetGValue(pixel)==255 ||
                GetGValue(pixel)!=GetBValue(pixel)) return 79;
#endif
            return 0;
        }
        const auto report = gui::benchmark(*app,[](const gui::Frame& frame) {
            renderer.draw(renderer.dc,frame);
            GdiFlush();
        });
        if (report.empty()) return 24;
        std::ofstream out("stroke-timing.txt");
        out << report;
        out.close();
        return out ? 0 : 23;
    }
    // Only the separate, opt-in synthetic smoke executable may automate a send.
    if (args == L"--live-test") return 40;
    ShowWindow(h,SW_SHOW);
    MSG m{};
    while (GetMessageW(&m,nullptr,0,0) > 0) {
        // A space activating a button must not enter the newly focused field.
        if (m.message != WM_KEYDOWN || m.wParam != VK_SPACE || app->editing()) TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR command,int) {
    const auto apartment = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr,IDC_CROSS);
    wc.lpszClassName = L"SlopigmentInk";
    RegisterClassW(&wc);
    const int d = int(GetDpiForSystem());
    const std::wstring_view args(command);
    // Extra whitespace or flags alongside the local demo must never select
    // a transport. A single exact option is the documented invocation.
    const bool simulate=args.find(L"--simulate-generation")!=std::wstring_view::npos;
    HWND h{};
    gui::Services services;
#ifdef SLOPIGMENT_GENERATION_UI
    if (args == L"--self-test") services.generate = gui::probe::offline_image;
    if (simulate) services = gui::simulated_generation();
#endif
    if (args != L"--self-test" && args != L"--bench-stroke" && args != L"--live-test" && !simulate)
        studio::codex::connect(services,studio::codex::local_cli());
    services.measure = [](View text,int size) { return renderer.measure(text,size); };
    if (args != L"--self-test" && args != L"--bench-stroke") {
        services.copy = [&](View text) { return copy_text(h,text); };
        services.paste = [&] { return paste_text(h); };
    }
    app = std::make_unique<gui::App>(std::move(services));
    h = CreateWindowW(wc.lpszClassName,L"Slopigment Studio",
        WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,
        std::min(GetSystemMetrics(SM_CXSCREEN),MulDiv(gui::App::initial.width,d,96)),
        std::min(GetSystemMetrics(SM_CYSCREEN),MulDiv(gui::App::initial.height,d,96)),nullptr,nullptr,instance,nullptr);
    if (h) ImmAssociateContext(h,nullptr);
    const int code = h ? run(h,args) : 2;
    if (h && IsWindow(h)) DestroyWindow(h);
    app.reset();
    if (SUCCEEDED(apartment)) CoUninitialize();
    return code;
}
