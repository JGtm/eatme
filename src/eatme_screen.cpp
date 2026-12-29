// EatMe screen: puts the EatMe page on the phone's own screen. GTA VI v1.0.2.1, VISE plugin. (c) 2026 Vausito, all rights reserved (see LICENSE.txt).
//
// The page is described by the script (scripts\eatme.luau) as short drawing lines, drawn here on the processor, then copied over
// the image of the phone's screen each time the game has finished drawing it. In memory only: no game file is touched.
//  - script to plugin: the game's own debug print native. No script of the game uses it; a block that starts with our mark is
//    taken here, anything else goes on to the game;
//  - drawing: Direct2D and DirectWrite, on a thread of ours;
//  - the phone's screen: a 512 x 1024 render target. D3D12's one Barrier method is watched; when such an image leaves the
//    "being drawn" state on a direct list, the page is copied into it first.
//  - the fridge: a bottle goes back by a row of the game's list; the player's back bends to the shelf;
//  - the bag: made by the game's own item factory, so that the game knows it as an item and not as a piece of scenery.
// Log: eatme_screen.log.
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#undef DrawText
#include <d3d12.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <xinput.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "minhook/include/MinHook.h"
typedef unsigned char u8; typedef unsigned u32; typedef unsigned long long u64;

static const int VERSION = 28;
static const u32 PW = 512, PH = 1024, PITCH = PW * 4;

static char g_log[MAX_PATH]; static wchar_t g_art[MAX_PATH]; static SRWLOCK g_lk = SRWLOCK_INIT;
static void say(const char* f, ...) {
    char b[900]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    SYSTEMTIME t; GetLocalTime(&t);
    AcquireSRWLockExclusive(&g_lk);
    if (FILE* o = fopen(g_log, "a")) { fprintf(o, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, b); fclose(o); }
    ReleaseSRWLockExclusive(&g_lk);
}
// Never raises an exception: LMB writes every one to its log, even those a plugin handles.
static bool peek(const void* s, void* d, size_t n) { SIZE_T g = 0; return ReadProcessMemory(GetCurrentProcess(), s, d, n, &g) && g == n; }

// ---- shared state ----
static HANDLE g_wake = 0;                       // wakes the drawing thread
static std::atomic<bool> g_want{false};         // the page is open in the phone
static std::atomic<DWORD> g_last{0};            // when the script last spoke: a script that stops must not leave its page behind
static std::atomic<u32> g_from{0}, g_drawn{0};  // first page asked for since it was opened; page the drawn image shows
static std::atomic<bool> g_hello{false};        // the script has spoken: the game runs, D3D12 can be looked at
static std::atomic<u32> g_state{0};             // 1: D3D12 watched, 2: a phone image was seen, 4: given up
static std::atomic<u32> g_copies{0};
static SRWLOCK g_textlk = SRWLOCK_INIT; static std::string g_text; static u32 g_textno = 0;     // latest page asked for
static SRWLOCK g_pagelk = SRWLOCK_INIT; static std::vector<u8> g_page; static u32 g_pageno = 0; // latest page drawn, RGBA

// ---- drawing ----
template <class T> static void drop(T*& p) { if (p) { p->Release(); p = 0; } }
struct Painter {
    IWICImagingFactory* wic = 0; ID2D1Factory* d2d = 0; IDWriteFactory* dw = 0;
    IWICBitmap* bmp = 0; ID2D1RenderTarget* rt = 0; ID2D1SolidColorBrush* br = 0;
    std::map<u32, IDWriteTextFormat*> fonts; struct Art { ID2D1Bitmap* at[3]; };  // full size, half, quarter: a picture drawn much smaller stays smooth
    std::map<std::string, Art> art; std::vector<ID2D1Layer*> layers;
    std::vector<ID2D1Geometry*> shapes; std::vector<int> clips; int bad = 0;

    bool start() {
        CoInitializeEx(0, COINIT_MULTITHREADED);
        HRESULT h = CoCreateInstance(CLSID_WICImagingFactory, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        if (SUCCEEDED(h)) h = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
        if (SUCCEEDED(h)) h = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw);
        if (SUCCEEDED(h)) h = wic->CreateBitmap(PW, PH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp);
        if (SUCCEEDED(h)) h = d2d->CreateWicBitmapRenderTarget(bmp, D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &rt);
        if (SUCCEEDED(h)) h = rt->CreateSolidColorBrush(D2D1::ColorF(0), &br);
        if (FAILED(h)) { say("drawing: not available (%08lX)", h); return false; }
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return true;
    }
    static D2D1_COLOR_F color(const char* s) { u32 v = (u32)strtoul(s, 0, 16); return D2D1::ColorF(v >> 8, (v & 255) / 255.f); }  // RRGGBBAA
    IDWriteTextFormat* font(int size10, int weight) {
        u32 k = (u32)size10 << 12 | (u32)weight; auto i = fonts.find(k); if (i != fonts.end()) return i->second;
        IDWriteTextFormat* f = 0;
        if (SUCCEEDED(dw->CreateTextFormat(L"Segoe UI", 0, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size10 / 10.f, L"en-us", &f))) {
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            IDWriteInlineObject* dots = 0; DWRITE_TRIMMING t = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, &dots))) { f->SetTrimming(&t, dots); drop(dots); }
        }
        return fonts[k] = f;
    }
    const Art& picture(const std::string& n) {
        auto i = art.find(n); if (i != art.end()) return i->second;
        Art b = {}; wchar_t w[MAX_PATH * 2];
        if (n.size() < 60 && n.find_first_of("/\\:") == std::string::npos && swprintf(w, MAX_PATH * 2, L"%s%S", g_art, n.c_str()) > 0) {
            IWICBitmapDecoder* d = 0; IWICBitmapFrameDecode* f = 0; IWICFormatConverter* c = 0;
            HRESULT h = wic->CreateDecoderFromFilename(w, 0, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d);
            if (SUCCEEDED(h)) h = d->GetFrame(0, &f);
            if (SUCCEEDED(h)) h = wic->CreateFormatConverter(&c);
            if (SUCCEEDED(h)) h = c->Initialize(f, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, 0, 0, WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(h)) h = rt->CreateBitmapFromWicBitmap(c, &b.at[0]);
            for (int k = 1; k < 3 && SUCCEEDED(h); k++) {
                UINT x = 0, y = 0; c->GetSize(&x, &y); IWICBitmapScaler* z = 0;
                if (SUCCEEDED(wic->CreateBitmapScaler(&z)) && SUCCEEDED(z->Initialize(c, std::max(1u, x >> k), std::max(1u, y >> k), WICBitmapInterpolationModeFant))) rt->CreateBitmapFromWicBitmap(z, &b.at[k]);
                drop(z);
            }
            if (FAILED(h)) say("picture %s: not read (%08lX)", n.c_str(), h);
            drop(c); drop(f); drop(d);
        }
        return art[n] = b;
    }
    void line(char* s) {
        char* f[14]; int n = 0; const char kind = s[0]; const int most = kind == 'T' ? 9 : 14;  // the words of a text may hold anything
        for (char* p = s; p && n < most;) { f[n++] = p; if (n == most) break; p = strchr(p, '\t'); if (p) *p++ = 0; }
        auto v = [&](int i) { float x = i < n ? (float)atof(f[i]) : 0; return std::isfinite(x) && fabsf(x) < 1e5f ? x : 0.f; };
        auto box = [&] { return D2D1::RoundedRect(D2D1::RectF(v(1), v(2), v(1) + v(3), v(2) + v(4)), v(5), v(5)); };
        if (kind == 'B' && n == 2) rt->Clear(color(f[1]));
        else if (kind == 'R' && n == 7) { br->SetColor(color(f[6])); rt->FillRoundedRectangle(box(), br); }
        else if (kind == 'O' && n == 8) { br->SetColor(color(f[7])); rt->DrawRoundedRectangle(box(), br, v(6)); }
        else if (kind == 'E' && n == 6) { br->SetColor(color(f[5])); rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(v(1), v(2)), v(3), v(4)), br); }
        else if (kind == 'L' && n == 7) { br->SetColor(color(f[6])); rt->DrawLine(D2D1::Point2F(v(1), v(2)), D2D1::Point2F(v(3), v(4)), br, v(5)); }
        else if (kind == 'G' && n == 8) {
            D2D1_GRADIENT_STOP g[2] = {{0, color(f[6])}, {1, color(f[7])}}; ID2D1GradientStopCollection* c = 0; ID2D1LinearGradientBrush* b = 0;
            if (SUCCEEDED(rt->CreateGradientStopCollection(g, 2, &c)) && SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(v(1), v(2)), D2D1::Point2F(v(1), v(2) + v(4))), c, &b))) rt->FillRoundedRectangle(box(), b);
            drop(b); drop(c);
        }
        else if (kind == 'I' && n == 11) {
            const Art& all = picture(f[1]);
            if (ID2D1Bitmap* b = all.at[0]) {
                const float much = v(4) > 0 ? (v(8) - v(6)) * b->GetSize().width / v(4) : 1;  // how many of its points for one of ours
                if (much > 3 && all.at[2]) b = all.at[2]; else if (much > 1.5f && all.at[1]) b = all.at[1];
                D2D1_SIZE_F z = b->GetSize(); D2D1_RECT_F from = D2D1::RectF(v(6) * z.width, v(7) * z.height, v(8) * z.width, v(9) * z.height);
                rt->DrawBitmap(b, D2D1::RectF(v(2), v(3), v(2) + v(4), v(3) + v(5)), v(10), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
            }
        }
        else if (kind == 'T' && n == 9) {
            wchar_t w[512]; int k = MultiByteToWideChar(CP_UTF8, 0, f[8], -1, w, 512); if (k < 2) return;
            IDWriteTextFormat* t = font((int)(v(3) * 10 + .5f), (int)v(4)); if (!t) return;
            const float wide = v(7) > 0 ? v(7) : 2000, left = f[5][0] == 'r' ? v(1) - wide : f[5][0] == 'c' ? v(1) - wide / 2 : v(1);
            t->SetTextAlignment(f[5][0] == 'r' ? DWRITE_TEXT_ALIGNMENT_TRAILING : f[5][0] == 'c' ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
            br->SetColor(color(f[6])); rt->DrawText(w, k - 1, t, D2D1::RectF(left, v(2), left + wide, v(2) + v(3) * 2), br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        else if (kind == 'C' && n == 6) {  // clip, round when asked
            if (v(5) > 0 && clips.size() < 16) {
                ID2D1RoundedRectangleGeometry* g = 0; ID2D1Layer* l = 0;
                if (SUCCEEDED(d2d->CreateRoundedRectangleGeometry(box(), &g)) && SUCCEEDED(rt->CreateLayer(&l))) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), g), l); clips.push_back(1); layers.push_back(l); shapes.push_back(g);
                } else { drop(g); bad++; }
            } else { rt->PushAxisAlignedClip(box().rect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE); clips.push_back(0); }
        }
        else if (kind == 'P') pop();
        else bad++;
    }
    void pop() { if (clips.empty()) return; if (clips.back()) rt->PopLayer(); else rt->PopAxisAlignedClip(); clips.pop_back(); }
    bool draw(std::string t, std::vector<u8>& out) {
        bad = 0; rt->BeginDraw(); rt->SetTransform(D2D1::Matrix3x2F::Identity()); rt->Clear(D2D1::ColorF(0x15100f));
        for (char* p = &t[0]; p && *p;) { char* e = strchr(p, '\n'); if (e) *e++ = 0; if (*p) line(p); p = e; }
        while (!clips.empty()) pop();
        HRESULT h = rt->EndDraw(); for (auto& l : layers) drop(l); for (auto& g : shapes) drop(g); layers.clear(); shapes.clear();
        static bool told = false; if ((FAILED(h) || bad) && !told) { told = true; say("drawing: %08lX, %d lines not understood", h, bad); }
        if (FAILED(h)) return false;
        WICRect r = {0, 0, (INT)PW, (INT)PH}; IWICBitmapLock* k = 0; UINT n = 0, stride = 0; BYTE* s = 0;
        if (FAILED(bmp->Lock(&r, WICBitmapLockRead, &k))) return false;
        k->GetStride(&stride); k->GetDataPointer(&n, &s); out.resize(PITCH * PH);
        for (u32 y = 0; y < PH; y++) {
            const u32* a = (const u32*)(s + y * stride); u32* b = (u32*)(&out[y * PITCH]);
            for (u32 x = 0; x < PW; x++) b[x] = (a[x] & 0xFF00FF00u) | (a[x] >> 16 & 255) | (a[x] & 255) << 16 | 0xFF000000u;  // BGRA to RGBA, opaque
        }
        drop(k); return true;
    }
};

// ---- the phone's screen ----
typedef void(STDMETHODCALLTYPE* BarrierFn)(ID3D12GraphicsCommandList7*, UINT32, const D3D12_BARRIER_GROUP*);
static BarrierFn g_barrier = 0;  // the runtime's own method
struct Upload { ID3D12Resource* res; u8* at; DWORD used; };
static SRWLOCK g_ringlk = SRWLOCK_INIT; static std::vector<Upload> g_ring; static int g_live = -1; static u32 g_liveno = 0;
struct Seen { ID3D12Resource* tex; u32 w, h; int fmt, mips, list, from, to; bool ours; u32 n; };
static Seen g_seen[48]; static int g_nseen = 0; static SRWLOCK g_seenlk = SRWLOCK_INIT;

static bool is_screen(const D3D12_RESOURCE_DESC& d) {
    return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width == PW && d.Height == PH && d.DepthOrArraySize == 1 && d.SampleDesc.Count == 1 &&
           (d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS);
}
// Does this barrier speak of the first (full size) level?
static bool first_level(const D3D12_BARRIER_SUBRESOURCE_RANGE& r) {
    if (r.NumMipLevels == 0) return r.IndexOrFirstMipLevel == 0 || r.IndexOrFirstMipLevel == 0xFFFFFFFFu;
    return r.IndexOrFirstMipLevel == 0 && r.FirstArraySlice == 0 && r.FirstPlane == 0;
}
// Every image twice as tall as wide, copied or not: if the phone's screen is not where we look, the log must say what is there.
static void note(ID3D12Resource* t, const D3D12_RESOURCE_DESC& d, const D3D12_TEXTURE_BARRIER& b, int list, bool ours) {
    AcquireSRWLockExclusive(&g_seenlk); int i = 0;
    while (i < g_nseen && !(g_seen[i].tex == t && g_seen[i].from == b.LayoutBefore && g_seen[i].to == b.LayoutAfter && g_seen[i].list == list)) i++;
    if (i < g_nseen) g_seen[i].n++; else if (i < 48) g_seen[g_nseen++] = {t, (u32)d.Width, d.Height, d.Format, d.MipLevels, list, b.LayoutBefore, b.LayoutAfter, ours, 1};
    ReleaseSRWLockExclusive(&g_seenlk);
}
static bool make_ring(ID3D12GraphicsCommandList* l) {
    ID3D12Device* d = 0; if (FAILED(l->GetDevice(IID_PPV_ARGS(&d)))) return false;
    D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_UPLOAD}; D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = PITCH * PH; rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (int i = 0; i < 12; i++) {
        Upload u = {}; void* p = 0; D3D12_RANGE none = {0, 0};
        if (FAILED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, 0, IID_PPV_ARGS(&u.res)))) break;
        if (FAILED(u.res->Map(0, &none, &p))) { u.res->Release(); break; }
        u.at = (u8*)p; u.used = GetTickCount() - 10000; g_ring.push_back(u);
    }
    d->Release(); if (g_ring.empty()) say("phone: no memory for the page"); return !g_ring.empty();
}
// The image to copy from: the newest page. A buffer is written again only when no list has used it for a while.
static ID3D12Resource* source(ID3D12GraphicsCommandList* l) {
    ID3D12Resource* r = 0; const DWORD now = GetTickCount();
    AcquireSRWLockExclusive(&g_ringlk);
    if (!g_ring.empty() || make_ring(l)) {
        AcquireSRWLockShared(&g_pagelk);
        if (g_pageno && g_pageno != g_liveno && g_page.size() == PITCH * PH) {
            int k = -1; for (int i = 0; i < (int)g_ring.size(); i++) if (i != g_live && now - g_ring[i].used > 170) { k = i; break; }
            if (k >= 0) { memcpy(g_ring[k].at, &g_page[0], PITCH * PH); g_live = k; g_liveno = g_pageno; }
        }
        ReleaseSRWLockShared(&g_pagelk);
        if (g_live >= 0) { g_ring[g_live].used = now; r = g_ring[g_live].res; }
    }
    ReleaseSRWLockExclusive(&g_ringlk);
    return r;
}
static void copy_page(ID3D12GraphicsCommandList7* l, ID3D12Resource* tex, DXGI_FORMAT fmt, D3D12_BARRIER_LAYOUT now) {
    ID3D12Resource* from = source(l); if (!from) return;
    const bool drawn = now == D3D12_BARRIER_LAYOUT_RENDER_TARGET;
    D3D12_TEXTURE_BARRIER b = {}; b.pResource = tex; b.LayoutBefore = now; b.LayoutAfter = D3D12_BARRIER_LAYOUT_COPY_DEST;
    b.SyncBefore = drawn ? D3D12_BARRIER_SYNC_RENDER_TARGET : D3D12_BARRIER_SYNC_COPY; b.AccessBefore = drawn ? D3D12_BARRIER_ACCESS_RENDER_TARGET : D3D12_BARRIER_ACCESS_COPY_DEST;
    b.SyncAfter = D3D12_BARRIER_SYNC_COPY; b.AccessAfter = D3D12_BARRIER_ACCESS_COPY_DEST;
    D3D12_BARRIER_GROUP g = {}; g.Type = D3D12_BARRIER_TYPE_TEXTURE; g.NumBarriers = 1; g.pTextureBarriers = &b;
    g_barrier(l, 1, &g);
    D3D12_TEXTURE_COPY_LOCATION to = {}, src = {}; to.pResource = tex; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = from; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = {fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : fmt, PW, PH, 1, PITCH};
    l->CopyTextureRegion(&to, 0, 0, 0, &src, 0);
    if (drawn) {  // back to what the game believes
        std::swap(b.LayoutBefore, b.LayoutAfter); std::swap(b.SyncBefore, b.SyncAfter); std::swap(b.AccessBefore, b.AccessAfter);
        g_barrier(l, 1, &g);
    }
    if (g_copies.fetch_add(1) == 0) say("phone: first page copied (image %p, format %d)", tex, fmt);
}
static void STDMETHODCALLTYPE my_barrier(ID3D12GraphicsCommandList7* l, UINT32 n, const D3D12_BARRIER_GROUP* g) {
    if (g_want.load(std::memory_order_acquire) && g && g_drawn >= g_from && GetTickCount() - g_last < 3000)
        for (UINT32 i = 0; i < n; i++) {
            if (g[i].Type != D3D12_BARRIER_TYPE_TEXTURE || !g[i].pTextureBarriers) continue;
            for (UINT32 k = 0; k < g[i].NumBarriers; k++) {
                const D3D12_TEXTURE_BARRIER& b = g[i].pTextureBarriers[k];
                if (!b.pResource || b.LayoutAfter == b.LayoutBefore || !first_level(b.Subresources)) continue;
                const D3D12_RESOURCE_DESC d = b.pResource->GetDesc(); if (d.Height != d.Width * 2 || d.Width < 256) continue;
                const D3D12_COMMAND_LIST_TYPE kind = l->GetType();
                const bool ours = is_screen(d) && kind == D3D12_COMMAND_LIST_TYPE_DIRECT &&
                                  (b.LayoutBefore == D3D12_BARRIER_LAYOUT_RENDER_TARGET || b.LayoutBefore == D3D12_BARRIER_LAYOUT_COPY_DEST);
                note(b.pResource, d, b, kind, ours);
                if (ours) { g_state |= 2; copy_page(l, b.pResource, d.Format, b.LayoutBefore); }
            }
        }
    g_barrier(l, n, g);
}
// The runtime's own Barrier method, read from the file of D3D12Core.dll: in memory the tables may already belong to another mod.
static void* own_method(void** table, int slot) {
    HMODULE m = 0; wchar_t path[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)table, &m) || !GetModuleFileNameW(m, path, MAX_PATH)) return 0;
    const u32 at = (u32)((u8*)(table + slot) - (u8*)m); void* r = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (f == INVALID_HANDLE_VALUE) return 0;
    auto rd = [&](u32 off, void* d, DWORD n) { DWORD g = 0; return SetFilePointer(f, (LONG)off, 0, FILE_BEGIN) == off && ReadFile(f, d, n, &g, 0) && g == n; };
    IMAGE_DOS_HEADER dh; IMAGE_NT_HEADERS64 nh;
    if (rd(0, &dh, sizeof dh) && rd((u32)dh.e_lfanew, &nh, sizeof nh) && nh.Signature == IMAGE_NT_SIGNATURE)
        for (int i = 0; i < nh.FileHeader.NumberOfSections; i++) {
            IMAGE_SECTION_HEADER s; if (!rd((u32)dh.e_lfanew + 24 + nh.FileHeader.SizeOfOptionalHeader + i * (u32)sizeof s, &s, sizeof s)) break;
            if (at < s.VirtualAddress || at + 8 > s.VirtualAddress + s.SizeOfRawData) continue;
            u64 v = 0; if (rd(at - s.VirtualAddress + s.PointerToRawData, &v, 8) && v > nh.OptionalHeader.ImageBase && v < nh.OptionalHeader.ImageBase + nh.OptionalHeader.SizeOfImage)
                r = (u8*)m + (v - nh.OptionalHeader.ImageBase);
        }
    CloseHandle(f); return r;
}
static bool watch_d3d12() {
    HMODULE m = GetModuleHandleW(L"d3d12.dll"); auto make = m ? (PFN_D3D12_CREATE_DEVICE)GetProcAddress(m, "D3D12CreateDevice") : 0;
    if (!make) { say("phone: this game does not run on D3D12"); return false; }
    ID3D12Device* d = 0; ID3D12CommandAllocator* a = 0; ID3D12GraphicsCommandList* l = 0; ID3D12GraphicsCommandList7* l7 = 0; void* fn = 0;
    HRESULT h = make(0, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&d));
    if (SUCCEEDED(h)) h = d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
    if (SUCCEEDED(h)) h = d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, 0, IID_PPV_ARGS(&l));
    if (SUCCEEDED(h)) h = l->QueryInterface(IID_PPV_ARGS(&l7));
    if (SUCCEEDED(h)) { l7->Close(); fn = own_method(*(void***)l7, 80); }  // Barrier: method 80 of ID3D12GraphicsCommandList7
    drop(l7); drop(l); drop(a); drop(d);
    if (!fn) { say("phone: D3D12's Barrier not found (%08lX)", h); return false; }
    MH_STATUS s = MH_CreateHook(fn, (void*)my_barrier, (void**)&g_barrier); if (s == MH_OK) s = MH_EnableHook(fn);
    if (s != MH_OK) { say("phone: D3D12's Barrier cannot be watched (%s)", MH_StatusToString(s)); return false; }
    say("phone: ready, D3D12's Barrier watched"); return true;
}

// ---- roads ----
// The game writes road positions into 16-byte aligned memory, which a script cannot give it. The script asks us, on its own thread:
// +0x30 near x, y, z, u32 which one (1: the closest), +0x40 toward x, y, z. We answer +0x50 u32 found (1 road, 2 its side), int node,
// x, y, z of a car's place on it, heading (radians), and x, y, z of the side of the road.
typedef void (*Handler)(void*);
static u8* g_game = 0;
struct Fn { u64 rva, hash; };
static const Fn F_NTH = {0x0445E500, 0x58088992BEEB1557}, F_VALID = {0x04460650, 0x0B0F4C34A7D65FD5}, F_WHERE = {0x0445F5C0, 0xDB211E0471728D00},
                F_SPAWN = {0x0445F450, 0xA4747B395C86E46E}, F_SIDE = {0x04469310, 0x737FF61BE90B904E};
static bool is_there(const Fn& f) {  // each of these functions holds its own 64-bit name
    u8 q[0x140]; if (!peek(g_game + f.rva, q, sizeof q)) return false;
    for (int i = 0; i + 10 <= (int)sizeof q; i++) if (q[i] == 0x48 && q[i + 1] == 0xB9 && !memcmp(q + i + 2, &f.hash, 8)) return true;
    return false;
}
static int g_roads = 0;  // 1 ready, -1 not this game
static bool ask_game(const Fn& f, u64* cells, u64* back) {
    struct { u64* cells; u64* back; int how; u32 pad; u64 more[5]; } c = {cells, back, 0};
    __try { ((Handler)(g_game + f.rva))(&c); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool sane(const float* v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && fabsf(v[0]) < 2e4f && fabsf(v[1]) < 2e4f && (v[0] != 0 || v[1] != 0); }
static void road(u8* p) {
    if (!g_roads) {
        g_roads = is_there(F_NTH) && is_there(F_VALID) && is_there(F_WHERE) && is_there(F_SPAWN) && is_there(F_SIDE) ? 1 : -1;
        say(g_roads > 0 ? "roads: ready" : "roads: the game's functions are not where they should be, no courier");
    }
    if (g_roads < 0) return;
    alignas(16) float near4[4] = {}, toward[4] = {}, node[4] = {}, place[4] = {}, side[4] = {}; float turn = 0, turn2 = 0; int which = 1, lanes = 0; u32 found = 0;
    memcpy(near4, p + 0x30, 12); memcpy(&which, p + 0x3C, 4); memcpy(toward, p + 0x40, 12);
    if (!sane(near4) || which < 1 || which > 64) return;
    alignas(16) u64 a[8] = {}, r[4] = {}; const float three = 3;
    memcpy(a, near4, 16); a[2] = (u32)which; a[3] = (u64)&turn; a[4] = (u64)&lanes; a[5] = 1; memcpy(&a[6], &three, 4);  // as the game's own scripts call it
    if (!ask_game(F_NTH, a, r)) return;
    const int id = (int)r[0];
    memset(a, 0, sizeof a); a[0] = (u32)id; r[0] = 0; if (id == 0 || id == -1 || !ask_game(F_VALID, a, r) || !(r[0] & 0xFF)) return;
    memset(a, 0, sizeof a); a[0] = (u32)id; a[1] = (u64)node; if (!ask_game(F_WHERE, a, r) || !sane(node)) return;
    memset(a, 0, sizeof a); a[0] = (u32)id; memcpy(&a[1], toward, 16); a[3] = (u64)place; a[4] = (u64)&turn2;
    if (ask_game(F_SPAWN, a, r) && sane(place) && fabsf(place[0] - node[0]) < 40 && fabsf(place[1] - node[1]) < 40 && std::isfinite(turn2)) turn = turn2; else memcpy(place, node, 16);
    if (!std::isfinite(turn)) turn = 0;
    found = 1;
    memset(a, 0, sizeof a); memcpy(a, node, 16); a[2] = 0xFFFFFFFFu; a[3] = (u64)side; r[0] = 0;
    if (ask_game(F_SIDE, a, r) && (r[0] & 0xFF) && sane(side) && fabsf(side[0] - node[0]) < 40 && fabsf(side[1] - node[1]) < 40) found = 2; else memcpy(side, place, 16);
    memcpy(p + 0x50, &found, 4); memcpy(p + 0x54, &id, 4); memcpy(p + 0x58, place, 12); memcpy(p + 0x64, &turn, 4); memcpy(p + 0x68, side, 12);
}

// ---- a real item ----
// The object a script can make has no item written on it (the game's _GET_OBJECT_ITEM_TYPE_HASH says 0), and the scripts that put
// down and stow what you carry read it there. The game's _CREATE_KIT_OBJECT_ASYNC makes a true item, but its answer goes to an
// object of the calling script; so we ask the factory behind it (27AC990) the same thing, with the same values, and only note the
// answer. The script then finds the new object near the place asked for, as it did before.
// Message 5: +0x30 u32 item, float x, y, z; answered at +0x40: 1 asked for, 0 not possible.
struct Call { void* data; void* run; void* copy; void* end; };  // the game's own callback: 32 bytes
typedef int (*Factory)(void* where, u32 item, const float* at, u32 kind, u8, u8, const Call* made, const Call* failed, const Call* asker, u32 script, u8, u8);
struct Code { u64 rva, sum; };  // a place in the game's code, and what its first 12 bytes give (FNV-1a): none of them is kept here
static u64 sum_of(const u8* q, int n) { u64 h = 0xCBF29CE484222325; for (int i = 0; i < n; i++) h = (h ^ q[i]) * 0x100000001B3; return h; }
static const Code C_MAKE = {0x027AC990, 0x045AA609D2BDB0DE}, C_SCRIPT = {0x04F61E80, 0x3108F3250B5802E7},
                  C_ASKER = {0x03EB7230, 0xB1B67E25DE4B59DD}, C_LABEL = {0x0523B630, 0x31A36054CF8F66A8},
                  C_MAY = {0x0302EDD0, 0x1672090DFEA57D13}, C_LET = {0x03058820, 0x2A9E4255B0A423E3};
static const u64 R_FACTORY = 0x0AB56D70;
static bool same(const Code& c) { u8 q[12]; return peek(g_game + c.rva, q, 12) && sum_of(q, 12) == c.sum; }
static u32 label(const u8* thing) {  // the item written on an object, 0 when there is none
    u32 id = 0, item = 0; u8* part = 0;
    __try { if (peek(thing + 0x9C, &id, 4) && (part = ((u8* (*)(u32))(g_game + C_LABEL.rva))(id))) peek(part + 0x10, &item, 4); } __except (EXCEPTION_EXECUTE_HANDLER) { item = 0; }
    return item;
}
static u64 on_made(void*, u32 no, u8* thing) { say("bag: made as an item (request %d, item written on it %08X)", (int)no, thing ? label(thing) : 0); return 0; }
static u64 on_failed(void*) { say("bag: the game could not make it"); return 0; }
static void on_copy(void* to, const void* from) { if (to) *(u32*)to = *(const u32*)from; }
static void on_end(void*) {}

// Only listens, for the log: does the game's script ask to put something down (the button was heard), does the game agree to put the bag down, and does it let go of it? The reason of a "no" is a number.
static const Code C_DROP = {0x044C4BD0, 0x5D496CB07F1ECD78}, C_THING = {0x007BA630, 0x73D83A75A26D2403};
static std::atomic<const u8*> g_down{0};  // the last thing the script asked to put down
static bool (*g_may)(u8*, u8*, u32, u8*) = 0; static void (*g_let)(u32*) = 0;
static std::atomic<u64> g_lastmay{0}; static std::atomic<DWORD> g_mayat{0}; static std::atomic<int> g_lines{0};
static bool is_bag(const u8* thing) { return thing == g_down; }
static u8* thing_of(const u64* id) { __try { return ((u8* (*)(const u64*))(g_game + C_THING.rva))(id); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static bool my_may(u8* who, u8* thing, u32 how, u8* why) {
    const bool yes = g_may(who, thing, how, why);
    if (thing && g_lines < 300 && is_bag(thing)) {
        u32 w[5] = {}; u8 mark = 0; if (why) peek(why + 0x38, w, sizeof w); peek(thing + 0xED, &mark, 1);
        u64 k = 14695981039346656037ull; for (u64 v : {(u64)thing, (u64)yes, (u64)how, (u64)(why != 0), (u64)w[0], (u64)w[1], (u64)w[2], (u64)w[3], (u64)w[4]}) k = (k ^ v) * 1099511628211ull;
        g_mayat = GetTickCount();
        if (g_lastmay.exchange(k) != k) { g_lines++; say("bag %p: may it be put down (%u)? %s, reasons %X %X %X %X %X%s, item written on it %08X, mark %02X", thing, how, yes ? "yes" : "NO", w[0], w[1], w[2], w[3], w[4], why ? "" : " (not asked)", label(thing), mark); }
    }
    return yes;
}
static void my_let(u32* p) {
    u32 q[2] = {}; if (GetTickCount() - g_mayat < 10000 && g_lines < 300 && peek(p, q, 8)) { g_lines++; say("the game lets go of something (%08X by %08X)", q[1], q[0]); }
    g_let(p);
}
static void (*g_drop)(void*) = 0;
static void my_drop(void* ctx) {  // _TASK_DROP_ENTITY: the ped (2 cells), then a block with the thing at +4
    u64* cells = 0; u8* block = 0; u64 id[2] = {}; int how = -1;
    if (peek((u8*)ctx + 0x10, &how, 4) && how >= 0 && peek(ctx, &cells, 8) && peek(cells + 2, &block, 8) && peek(block + 4, id, 16)) {
        const u8* thing = id[0] ? thing_of(id) : 0; g_down = thing; g_mayat = GetTickCount();
        if (g_lines < 300) { g_lines++; say("the script asks to put down %p", thing); }
    }
    g_drop(ctx);
}
static void listen_bag() {
    if (same(C_DROP) && same(C_THING)) {
        MH_STATUS s = MH_CreateHook(g_game + C_DROP.rva, (void*)my_drop, (void**)&g_drop); if (s == MH_OK) s = MH_EnableHook(g_game + C_DROP.rva);
        say("bag: listening to the script asking to put it down (%s)", MH_StatusToString(s));
    } else say("bag: the script's request to put it down is not where it should be, it is not written here");
    if (!same(C_MAY) || !same(C_LET) || !same(C_LABEL)) { say("bag: the game's code differs, putting it down is not written here"); return; }
    MH_STATUS s = MH_CreateHook(g_game + C_MAY.rva, (void*)my_may, (void**)&g_may); if (s == MH_OK) s = MH_EnableHook(g_game + C_MAY.rva);
    if (s == MH_OK) s = MH_CreateHook(g_game + C_LET.rva, (void*)my_let, (void**)&g_let); if (s == MH_OK) s = MH_EnableHook(g_game + C_LET.rva);
    say("bag: listening to the game putting it down (%s)", MH_StatusToString(s));
}
static int g_items = 0;  // 1 ready, -1 not this game
static int ask_factory(void* where, u32 item, const float* at) {
    __try {
        u32 script = 0; ((void (*)(u32*))(g_game + C_SCRIPT.rva))(&script);
        u32 none = 0; const Call made = {&none, (void*)on_made, (void*)on_copy, (void*)on_end}, failed = {&none, (void*)on_failed, (void*)on_copy, (void*)on_end},
                                asker = {&script, g_game + C_ASKER.rva, (void*)on_copy, (void*)on_end};
        return ((Factory)(g_game + C_MAKE.rva))(where, item, at, 5, 0, 1, &made, &failed, &asker, script, 1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
static void item(u8* p) {
    const u32 no = 0, yes = 1; memcpy(p + 0x40, &no, 4);
    if (!g_items) {
        g_items = same(C_MAKE) && same(C_SCRIPT) && same(C_ASKER) && same(C_LABEL) ? 1 : -1;
        say(g_items > 0 ? "bag: the game's item factory is there" : "bag: the item factory is not where it should be, a plain object is used");
    }
    void* where = 0; u32 what; float v[4] = {}; memcpy(&what, p + 0x30, 4); memcpy(v, p + 0x34, 12);
    if (g_items < 0 || !what || !sane(v) || !peek(g_game + R_FACTORY, &where, 8) || !where) return;
    alignas(32) float at[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, v[0], v[1], v[2], 0};
    const int n = ask_factory(where, what, at); say("bag: item %08X asked for (%d)", what, n);
    if (n == -2) g_items = -1;
    if (n >= 0) memcpy(p + 0x40, &yes, 4);
}

// ---- which article the box is ----
// To stow what you carry, the game's script asks "which article is this?" (_GET_OBJECT_ITEM_HASH, one function behind it) and keeps that
// article in the trunk; with no answer it leaves it in your arms, without a word. It asks again the moment you take the thing out, to strike
// it off the trunk's list: no answer then, and another one comes out next time (seen in game). The shop bag has its answer by its model.
// This model of box has none, though the game's catalogue has an article with that very model, "Sahara Package #2". So the answer goes with
// the model too, from the first moment, and only when the game has none.
static const Code C_ITEM = {0x00312470, 0xC8B2BFC76F041890};
static const u64 BOX_MODEL = 0x60338674346D1BE4ull;  // prop_am_box_cardboard_sahara_02a_carry
static const u32 BOX_ARTICLE = 0xDBEAE94F;
static void* (*g_which)(u32*, const u8*, void*, u8) = 0;
static std::atomic<u32> g_asked{0};
static bool is_box(const u8* thing) {  // read as the game's own function just did (4FA4CB0)
    __try { const u8* a = *(const u8* const*)(thing + 0x20); return a && *(const u64*)(a + 0x60) == BOX_MODEL; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void* my_which(u32* out, const u8* thing, void* c, u8 d) {
    void* r = g_which(out, thing, c, d);
    if (thing && !*out && is_box(thing)) { *out = BOX_ARTICLE; if (!g_asked++) say("box: the game asked which article it is, and was told"); }
    return r;
}
static void listen_items() {
    if (!same(C_ITEM)) { say("box: the game's code differs, it cannot go in a trunk"); return; }
    MH_STATUS s = MH_CreateHook(g_game + C_ITEM.rva, (void*)my_which, (void**)&g_which); if (s == MH_OK) s = MH_EnableHook(g_game + C_ITEM.rva);
    say("box: listening to the game asking which article a thing is (%s)", MH_StatusToString(s));
}

// ---- the storage at home ----
// The game keeps what you have at home in your inventory: you, then a box, then a slot for the groceries. Its scripts add with
// _INVENTORY_ADD_ITEM_BY_GUID and take one out with _INVENTORY_USE_STACKABLE_ITEM. Both want an object only a game script can
// make; they look at its kind (one number), then copy its fields. We hand them the same fields, laid out the same way.
// Message 6: +0x30 u32 what (1 add, 2 use), int inventory, u32 item, u32 slot, +0x40 16 bytes, the box to add to or
// the thing to use, +0x50 int how many;
// answered at +0x54: u32 taken by the game (1 yes), int its answer.
static const Fn F_ADD = {0x03E89270, 0x89A26B655BE4EE2C}, F_USE = {0x03E8B8B0, 0x57630A15EAAA0AC4};
static const u64 R_NONE = 0x0AB3CD80;  // the answer the game gives when it did nothing
static const u32 W_DEFAULT = 0xE4DF46D5, W_USED = 0x518E5C1C, W_SAFEHOUSE = 0x49A9A2D1;
struct Kind { u64 a, b, name; };
#pragma pack(push, 4)
struct Add { const Kind* kind; u32 why, zero, where; u32 no[4]; u32 item; int n; u32 box[4]; u32 slot; int path; u32 more; const void* extra; };
struct Use { const Kind* kind; u32 why, zero, where, item; u32 box[4]; long long n; };
#pragma pack(pop)
static_assert(offsetof(Add, item) == 0x24 && offsetof(Add, box) == 0x2C && offsetof(Add, path) == 0x40 && offsetof(Add, extra) == 0x48 && offsetof(Use, box) == 0x18 && offsetof(Use, n) == 0x28, "as the game's scripts lay them out");
static int g_store = 0;  // 1 ready, -1 not this game
static void store(u8* p) {
    const u32 zero[2] = {}; memcpy(p + 0x54, zero, 8);
    if (!g_store) {
        g_store = is_there(F_ADD) && is_there(F_USE) ? 1 : -1;
        say(g_store > 0 ? "storage: the game's functions are there" : "storage: the game's functions are not where they should be, it is left alone");
    }
    u32 what, item, slot, box[4], none = 0; int inv, n; memcpy(&what, p + 0x30, 4); memcpy(&inv, p + 0x34, 4); memcpy(&item, p + 0x38, 4); memcpy(&slot, p + 0x3C, 4); memcpy(box, p + 0x40, 16); memcpy(&n, p + 0x50, 4);
    if (g_store < 0 || (what != 1 && what != 2) || inv == 0 || inv == -1 || !item || !slot || !(box[0] | box[1] | box[2] | box[3]) || n < 1 || n > 24 || !peek(g_game + R_NONE, &none, 4)) return;
    static const Kind k_add = {0, 0, 0xD21B3990DF027728}, k_use = {0, 0, 0x5C1D1191FBC36CF7};
    alignas(16) Add a = {}; alignas(16) Use u = {}; u64 c[2] = {(u32)inv, 0}, r[2] = {none, 0};
    if (what == 1) { a.kind = &k_add; a.why = W_DEFAULT; a.where = W_SAFEHOUSE; a.item = item; a.n = n; memcpy(a.box, box, 16); a.slot = slot; a.path = -1; c[1] = (u64)&a; }
    else { u.kind = &k_use; u.why = W_USED; u.where = W_SAFEHOUSE; u.item = item; memcpy(u.box, box, 16); u.n = n; c[1] = (u64)&u; }
    if (!ask_game(what == 1 ? F_ADD : F_USE, c, r)) { g_store = -1; say("storage: the game's function failed, not asked again"); return; }
    const u32 yes = (u32)r[0] != none; const int said = (int)r[0]; memcpy(p + 0x54, &yes, 4); memcpy(p + 0x58, &said, 4);
    say("storage: %s %d of %08X: %s (%d)", what == 1 ? "add" : "use", n, item, yes ? "taken by the game" : "refused", said);
}

// ---- the back and the arm ----
// The game's own take from a fridge turns the shoulders and stretches the arm to the shelf. The game works out where each bone is once a frame
// for each body, in one function: just after it, and for the player's body only, the spine turns a little and the arm is laid out to the
// place asked for; all that hangs from them follows. The hand holds the bottle as before. Bones: X along the bone, Y forward, Z left for the
// spine, and the elbow folds around +Z (read in the game's own moves).
// The body's sheet: [+0] the places, 30 bytes each (turn, place, size): N seen from the bone before, then the root, then N in the room; then the
// number of the place of each bone (-1: none). +1D8: N; +14 and +18: how many groups of bones, and the groups (+6C: how many bones).
// Message 8: +0x30 what (1 lean and reach, 2 the bottle is on its shelf: tell the script "back"), +0x34 forward, +0x38 to the left (radians),
// +0x3C how far on its way the arm is (0 to 1), +0x40 the ped, +0x58 which arm (0 none, 1 right, 2 left), +0x5C the place in the world, +0x68 the same seen from the ped, +0x78 where he faces, for the bag only;
// answered at +0x50: lean: 1 ready, 0 not possible; back: see send_back; +0x54: how many times the body was moved; +0x74: m from the hand to the place.
typedef void (*Pose)(u8*, void*, void*); static Pose g_pose = 0;
static const Code C_POSE = {0x04DA5789, 0xA69E6602820A5E53},  // inside the function: Kerosene listens at its start too
                  C_PED = {0x0526E340, 0x353A71D899F773F1}, C_PART = {0x04FA1050, 0x319C9454CF89A056},
                  C_BODY = {0x04E25870, 0x4CB69C9DA11570BC}, C_BONE = {0x000746E0, 0x045AA609D2BDB0DE};
static const u64 R_POSE = 0x04DA5740; static const int BENDS = 8, ARMS = 4, BONES = BENDS + 2 * ARMS, MOST = 1400;
struct Bend { const char* bone; float fore, side; };
static const Bend BEND[BONES] = {{"skel_spine0", .40f, .12f}, {"skel_spine1", .25f, .17f}, {"skel_spine2", .15f, .20f}, {"skel_spine3", .10f, .20f}, {"skel_spine4", .05f, .17f}, {"skel_spine5", .05f, .14f},
                                 {"skel_neck0", -.25f, -.30f}, {"skel_neck1", -.25f, -.30f},  // the head keeps looking at the shelf
                                 {"skel_r_clavicle"}, {"skel_r_upperarm"}, {"skel_r_forearm"}, {"skel_r_hand"}, {"skel_l_clavicle"}, {"skel_l_upperarm"}, {"skel_l_forearm"}, {"skel_l_hand"}};
static const float RAISE = .32f, WRIST = .95f, FULL = .985f;  // radians: the shoulder's own part, the wrist's; an arm is never quite straight
static std::atomic<u8*> g_body_of{0}; static int g_bone[BONES]; static std::atomic<float> g_fore{0}, g_side{0}; static std::atomic<DWORD> g_bendat{0}; static std::atomic<u32> g_bent{0};
struct Turn { float x, y, z, w; }; struct Vec { float x, y, z; };
static Turn operator*(const Turn& a, const Turn& b) { return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z}; }
static Vec turned(const Turn& q, const Vec& v) {
    const Vec t = {2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
    return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}
static Vec operator+(const Vec& a, const Vec& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; } static Vec operator-(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; } static Vec operator*(const Vec& a, float k) { return {a.x * k, a.y * k, a.z * k}; }
static float dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; } static Vec cross(const Vec& a, const Vec& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static float len(const Vec& a) { return sqrtf(dot(a, a)); } static Vec unit(const Vec& a, const Vec& other) { const float l = len(a); return l > 1e-4f ? a * (1 / l) : other; } static Turn back(const Turn& q) { return {-q.x, -q.y, -q.z, q.w}; }
static Turn unit(const Turn& q) { const float l = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return l > .5f && l < 2 ? Turn{q.x / l, q.y / l, q.z / l, q.w / l} : Turn{0, 0, 0, 1}; }
static Turn around(const Vec& axis, float a) { const float s = sinf(a / 2); return {axis.x * s, axis.y * s, axis.z * s, cosf(a / 2)}; }
static Turn toward(const Vec& a, const Vec& b, float most) {  // from one direction to another (both 1 long), at most that much
    const Vec c = cross(a, b); const float s = len(c); if (s < 1e-5f) return {0, 0, 0, 1}; return around(c * (1 / s), (std::min)(atan2f(s, dot(a, b)), most));
}
struct Reach { float k; int arm; Vec world, seen; float fx, fy; };  // fx, fy: where he faces (twice as long on the way back); told when the place is the bag on his other arm: round in front of him, never through him
 static Reach g_reach = {}; static SRWLOCK g_reachlk = SRWLOCK_INIT; static std::atomic<float> g_left{0};
struct Carry { Turn q; Vec t; Vec at(const Vec& v) const { return turned(q, v) + t; } };
// Clothes (seen in game: the sleeve stayed where the arm had been): theirs are the bones after the body's own, and the game works them out on its own,
// as cloth, from the pose it knows. So what hangs from the arm is written down, and looked at again just before the game dresses the body
// (F_DRESS reads the places of the bones for the skin and the clothes): a piece found where the arm is not goes back on it.
struct Worn { short at, piece; Carry move; Vec was, put; };  // piece: 1 clothes, 0 the body's own; was, put: before and after the arm moved, from the root
static struct { u8* mem; DWORD t; int n; Worn w[MOST]; } g_worn = {}; static SRWLOCK g_wornlk = SRWLOCK_INIT;
static const int WEARS = 3 * 2 * 20; static int g_wear[WEARS], g_wearon[WEARS], g_wearof[WEARS], g_wears = 0;  // pieces known by their name, and what of the arm they are on: 1 its upper part, 2 the forearm
static std::atomic<u32> g_looks{0}, g_again{0}, g_with{0}, g_hung{0}, g_named{0}; static std::atomic<float> g_far{0};
typedef u64 (*Dress)(u8*, u64, u64, u64, u64, u64, u64); static Dress g_dress = 0;
static const u64 R_DRESS = 0x04E332B0; static const Code C_DRESS = {0x04E332BC, 0x11255163A2C26BEE};
static bool bend_body(u8* s, float fore, float side, const Reach& want) {
    u8* base = *(u8**)s; const int n = *(int*)(s + 0x1D8), groups = *(int*)(s + 0x14), first = *(int*)(s + 0x1D0); int bones = 0;
    if (!base || n < 8 || n > MOST || groups < 1 || groups > 48) return false;
    for (int i = 0; i < groups; i++) bones += *(unsigned short*)(*(u8**)(s + 0x18 + i * 8) + 0x6C);
    if (bones < 8 || bones > MOST) return false;
    const short *place = (const short*)(base + (size_t)n * 0x60 + 0x30), *up = *(const short**)(*(u8**)(s + 0x18) + 0x40), *up2 = *(const short**)(s + 0x198);
    auto room_of = [&](int bone) { return (float*)(base + (size_t)(n + 1 + place[bone]) * 0x30); }; const float* root = (const float*)(base + (size_t)n * 0x30); const Vec o = {root[4], root[5], root[6]};
    auto spot = [&](int bone) { const float* r = room_of(bone); return Vec{r[4], r[5], r[6]} - o; };  // counted from the root: a place in the world is too far away for exact turns
    // the arm: its four bones, and the place told in the room the body is worked out in (the world, or around the ped: seen by where the root is)
    int arm[ARMS] = {-1, -1, -1, -1}; bool reach = want.arm == 1 || want.arm == 2; Vec goal = {}, elbow = {}, wrist = {};
    if (reach && want.k > .001f) {
        for (int j = 0; j < ARMS; j++) { arm[j] = g_bone[BENDS + (want.arm - 1) * ARMS + j]; if (arm[j] <= 0 || arm[j] >= bones || place[arm[j]] < 0 || place[arm[j]] >= n || (j && arm[j] <= arm[j - 1])) reach = false; }
        goal = (len(o) < 5 ? want.seen : want.world) - o;
        if (reach && !(len(goal - spot(arm[1])) < 1.6f)) reach = false;  // not in front of him: nothing to reach
    } else reach = false;
    if (!reach) arm[0] = arm[1] = arm[2] = arm[3] = -1;
    Carry d[BONES + 1] = {{{0, 0, 0, 1}, {0, 0, 0}}}; u8 by[MOST]; int nd = 1;  // by: which of these moves carries the bone
    const bool bag = want.fx || want.fy, home = want.fx * want.fx + want.fy * want.fy > 2.25f; int on[ARMS] = {}, named = 0, hung = 0;  // on: the moves of the arm
    g_worn.n = 0; g_worn.mem = base; g_worn.t = GetTickCount();
    for (int i = 0; i < bones; i++) {
        const int p = i < first ? up[i] : up2[i - first], at = place[i]; int k = p >= 0 && p < i ? by[p] : 0, b = 0, a = 0;
        while (b < BENDS && g_bone[b] != i) b++; while (a < ARMS && arm[a] != i) a++;
        if (bag && i >= first && k < on[1]) for (int j = 0; j < g_wears; j++) if (g_wear[j] == i && g_wearof[j] == want.arm && on[g_wearon[j]]) { k = on[g_wearon[j]]; named++; break; }  // a sleeve that hangs from elsewhere
        by[i] = (u8)k; if (at < 0 || at >= n) continue;
        float *own = (float*)(base + at * 0x30), *room = (float*)(base + (size_t)(n + 1 + at) * 0x30);
        const Turn g = {room[0], room[1], room[2], room[3]}; const Vec here = d[k].at(Vec{room[4], room[5], room[6]} - o); Turn r = {0, 0, 0, 1};  // r: this bone's own turn, once carried
        if (b < BENDS) {
            const float z = fore * BEND[b].fore, x = side * BEND[b].side, w = sqrtf(z * z + x * x);
            if (w > 1e-6f) { const float h = sinf(w / 2) / w; const Turn c = unit(d[k].q * g); r = c * Turn{x * h, 0, z * h, cosf(w / 2)} * back(c); }
        } else if (a == 0) { const Vec to = d[k].at(spot(arm[1])) - here; r = toward(unit(to, {1, 0, 0}), unit(goal - here, {1, 0, 0}), RAISE * want.k); }
        else if (a == 1) {  // shoulder, elbow, wrist: the wrist goes straight from where the game holds it to the place, the elbow falls under it.
            // To the bag it goes round in front of the chest and over the bag from the front, as the game's own move; lower, for here the shoulders do not turn. It comes back lower still, in front of the belly.
            const Vec e = d[k].at(spot(arm[2])), w = d[k].at(spot(arm[3])); const float u = want.k, v = 1 - u;
            const Vec front = len(o) < 5 ? Vec{0, 1, 0} : unit(Vec{want.fx, want.fy, 0}, {0, 1, 0}), right = Vec{front.y, -front.x, 0} * (want.arm == 1 ? 1.f : -1.f), top = {0, 0, 1};
            const Vec c1 = home ? w + right * .06f + front * .30f + top * .12f : w + right * .08f + front * .35f + top * .08f, c2 = goal + right * .15f + front * (home ? .25f : .35f) + top * (home ? 0.f : .05f), to = bag ? w * (v * v * v) + c1 * (3 * v * v * u) + c2 * (3 * v * u * u) + goal * (u * u * u) : w + (goal - w) * u; const float l1 = len(e - here), l2 = len(w - e), full = (l1 + l2) * (FULL + (1 - FULL) * (1 - want.k)), gap = len(to - here);
            if (l1 < .05f || l2 < .05f) { arm[2] = arm[3] = -1; a = ARMS; }
            else {
                const Vec u0 = (e - here) * (1 / l1), f0 = (w - e) * (1 / l2), line = unit(to - here, u0); const float dist = (std::max)((std::min)(gap, full), fabsf(l1 - l2) + .05f), along = (l1 * l1 - l2 * l2 + dist * dist) / (2 * dist), off = sqrtf((std::max)(0.f, l1 * l1 - along * along));
                const Vec out = unit(here - d[k].at(spot(arm[0])), {0, 0, 0}), down = Vec{out.x * .35f, out.y * .35f, -1}, was = (e - here) - line * dot(e - here, line), side1 = down - line * dot(down, line);
                const Vec under = unit(side1, {0, 0, -1}), line0 = unit(w - here, u0), was0 = (e - here) - line0 * dot(e - here, line0);
                const Vec lift = unit(was0, under) * (v * v) + (right * .40f + front * .50f - top * .75f) * (2 * u * v) + (right * .28f + front * .88f - top * .35f) * (u * u);
                const Vec pole = bag ? unit(lift - line * dot(lift, line), under) : unit(unit(was, under) * v + under * u, under);
                elbow = here + line * along + pole * off; wrist = here + line * dist; g_left = len(goal - wrist);
                const Vec u1 = (elbow - here) * (1 / l1), f1 = (wrist - elbow) * (1 / l2), z0 = turned(d[k].q * g, {0, 0, 1}), h0 = unit(cross(u0, f0), z0), h1 = unit(cross(u1, f1), z0); r = toward(u0, u1, 4); const Vec h = turned(r, len(cross(u0, f0)) > .1f ? h0 : z0);
                r = around(u1, atan2f(dot(cross(h, h1), u1), dot(h, h1))) * r;  // the elbow keeps folding the way it does
            }
        } else if (a == 2) { const Vec w = d[k].at(spot(arm[3])); r = toward(unit(w - here, {1, 0, 0}), unit(wrist - here, {1, 0, 0}), 4); }
        else if (a == 3) r = toward(turned(d[k].q, {0, 0, 1}), {0, 0, 1}, WRIST);  // what stood up in the hand stays up, as far as a wrist goes
        if (fabsf(r.x) + fabsf(r.y) + fabsf(r.z) > 1e-6f && nd <= BONES) {
            r = unit(r); const Turn c = unit(d[k].q * g), m = unit(Turn{own[0], own[1], own[2], own[3]} * (back(c) * r * c));  // 1 long each time: the smallest excess would grow at every bone
            d[nd].q = unit(r * d[k].q); d[nd].t = turned(r, d[k].t - here) + here; k = nd++; by[i] = (u8)k; memcpy(own, &m, 16); if (a < ARMS) on[a] = k;
        }
        if (!k) continue;
        const Vec was = Vec{room[4], room[5], room[6]} - o; const Turn t = d[k].q * g; memcpy(room, &t, 16); room[4] = here.x + o.x; room[5] = here.y + o.y; room[6] = here.z + o.z;
        if (bag && (on[0] || on[1])) { const short piece = i >= first; Worn& x = g_worn.w[g_worn.n++]; x = {(short)at, piece, d[k], was, Vec{room[4], room[5], room[6]} - o}; hung += piece; }
    }
    if (bag) { g_hung = (u32)hung; g_named = (u32)named; }
    return nd > 1;
}
static void look_again(u8* s) {  // just before the body is dressed
    u8* base = *(u8**)s; const int n = *(int*)(s + 0x1D8); if (base != g_worn.mem || GetTickCount() - g_worn.t > 100 || n < 8 || n > MOST) return;
    const float* root = (const float*)(base + (size_t)n * 0x30); const Vec o = {root[4], root[5], root[6]}; float was[2] = {}, put[2] = {}; int moved[2] = {}; g_looks++;
    auto room_of = [&](const Worn& x) { return (float*)(base + (size_t)(n + 1 + x.at) * 0x30); }; auto spot = [&](const Worn& x) { const float* r = room_of(x); return Vec{r[4], r[5], r[6]} - o; };
    for (int i = 0; i < g_worn.n; i++) { const Worn& x = g_worn.w[i]; const Vec p = spot(x); const float a = len(p - x.put); if (a < 1e-4f) continue; moved[x.piece]++; put[x.piece] += a; was[x.piece] += len(p - x.was); }
    for (int j = 0; j < 2; j++) {
        if (!moved[j]) continue; const bool left = was[j] < put[j]; (left ? g_again : g_with)++;  // nearer to where the arm was than to where it is: left behind
        for (int i = 0; i < g_worn.n; i++) {
            Worn& x = g_worn.w[i]; if (x.piece != j) continue; const Vec p = spot(x); if (len(p - x.put) < 1e-4f) continue; if (!left) { x.put = p; continue; }
            float* r = room_of(x); const Vec q = x.move.at(p); const Turn t = x.move.q * Turn{r[0], r[1], r[2], r[3]}; const float f = len(q - p); if (f > g_far) g_far = f;
            memcpy(r, &t, 16); r[4] = q.x + o.x; r[5] = q.y + o.y; r[6] = q.z + o.z; x.was = p; x.put = spot(x);
        }
    }
}
static u64 my_dress(u8* s, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    if (s && s == g_body_of.load(std::memory_order_acquire) && g_worn.n) {  // several at once for one body: the first puts all back, the others wait for it
        AcquireSRWLockExclusive(&g_wornlk); __try { look_again(s); } __except (EXCEPTION_EXECUTE_HANDLER) { g_body_of = 0; } ReleaseSRWLockExclusive(&g_wornlk);
    }
    return g_dress(s, a, b, c, d, e, f);
}
static void my_pose(u8* s, void* from, void* map) {
    g_pose(s, from, map); if (s != g_body_of.load(std::memory_order_acquire)) return;
    const float f = g_fore, l = g_side; AcquireSRWLockShared(&g_reachlk); const Reach r = g_reach; ReleaseSRWLockShared(&g_reachlk);
    AcquireSRWLockExclusive(&g_wornlk); g_worn.n = 0; ReleaseSRWLockExclusive(&g_wornlk);
    if (GetTickCount() - g_bendat > 250 || (fabsf(f) < .002f && fabsf(l) < .002f && (!r.arm || r.k < .002f))) return;  // the script no longer asks: as the game has it
    AcquireSRWLockExclusive(&g_wornlk); __try { if (bend_body(s, f, l, r)) g_bent++; } __except (EXCEPTION_EXECUTE_HANDLER) { g_body_of = 0; g_worn.n = 0; } ReleaseSRWLockExclusive(&g_wornlk);
}
static int g_bends = 0;  // 1 ready, -1 not this game
static void listen_body() {  // when a fridge is first set up, or the arm first asked for: Kerosene, which also listens there, only does so once you are in the game
    if (g_bends) return; g_bends = -1;
    if (!same(C_POSE) || !same(C_PED) || !same(C_PART) || !same(C_BODY) || !same(C_BONE)) { say("body: the game's functions are not where they should be, it will not lean"); return; }
    u8 q[14] = {}; peek(g_game + R_POSE, q, 14); MH_STATUS s = MH_CreateHook(g_game + R_POSE, (void*)my_pose, (void**)&g_pose); if (s == MH_OK) s = MH_EnableHook(g_game + R_POSE);
    if (s == MH_OK) g_bends = 1; say("body: can lean (%s), %s", MH_StatusToString(s), q[0] == 0x41 && q[1] == 0x57 ? "nobody else there" : "after another mod's change");
    if (s != MH_OK) return; if (!same(C_DRESS)) { say("clothes: the game's function is not where it should be, a sleeve may stay behind"); return; }
    s = MH_CreateHook(g_game + R_DRESS, (void*)my_dress, (void**)&g_dress); if (s == MH_OK) s = MH_EnableHook(g_game + R_DRESS); say("clothes: looked at before they are drawn (%s)", MH_StatusToString(s));
}
static u8* body_of(const u64* ped) {
    __try {
        u8* e = ((u8* (*)(const u64*))(g_game + C_PED.rva))(ped); if (!e) return 0;
        u8* part = ((u8* (*)(u32))(g_game + C_PART.rva))(*(u32*)(e + 0x9C)); if (!part) return 0;
        u8* o = (u8*)(*(u64*)(part + 8) & ~15ull); if (!o || !((bool (*)(u8*))(g_game + C_BODY.rva))(o)) return 0;
        if (u8* s = (*(u8* (***)(u8*))o)[0xA8 / 8](o)) return s;
        u8* f = *(u8**)(o + 0xF0); return f ? *(u8**)(f + 0x10) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static u32 hash_of(const char* w) { u32 h = 0; for (; *w; w++) { h += (u8)*w; h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; return h + (h << 15); }
static int bone_of(u8* s, const char* w) { int i = -1; __try { return ((bool (*)(u8*, u32, int*))(g_game + C_BONE.rva))(s, hash_of(w), &i) ? i : -1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static u32 bend(const u64* ped, float fore, float side, Reach r) {
    if (g_bends < 1) return 0; for (float v : {fore, side, r.k, r.world.x, r.world.y, r.world.z, r.seen.x, r.seen.y, r.seen.z, r.fx, r.fy}) if (!std::isfinite(v)) return 0;
    u8* s = body_of(ped); if (!s) { g_body_of = 0; return 0; }
    static u8* known = 0; static int found = 0, many = 0, kinds = 0; const int many_now = *(int*)(s + 0x1D8), kinds_now = *(int*)(s + 0x14);
    if (s != known || many != many_now || kinds != kinds_now) {  // other clothes: other bones after the body's own
        g_body_of = 0; known = s; many = many_now; kinds = kinds_now; found = 0; g_wears = 0;
        for (const char* set : {"u01", "cull", "srfl"}) for (const char* arm : {"r", "l"}) for (const char* part : {"upperarm01", "upperarm02", "elbow", "forearm01", "forearm02"}) for (const char* side : {"cb", "cf", "i", "o"}) {
            char w[48]; snprintf(w, sizeof w, "gm_%s_%s_%s_%s", set, arm, part, side); const int i = bone_of(s, w); if (i > 0) { g_wear[g_wears] = i; g_wearon[g_wears++] = part[0] == 'u' ? 1 : 2; g_wearof[g_wears - 1] = arm[0] == 'r' ? 1 : 2; }
        }
        for (int i = 0; i < BONES; i++) { g_bone[i] = bone_of(s, BEND[i].bone); found += g_bone[i] > 0; }
        say("body: %p, %d places, %d kinds, %d of the %d bones known, %d pieces of sleeves", s, many, kinds, found, BONES, g_wears);
    }
    if (found < BONES) return 0;
    r.k = (std::max)(0.f, (std::min)(1.f, r.k)); static int part = 0;  // of the way to the bag: 0 not there yet, 1 there; told once on the way back
    if (!r.fx && !r.fy) part = 0; else if (r.k > .97f) part = 1; else if (part && r.k < .5f) {
        part = 0; say("clothes: %u pieces on the arm (%u by their name), looked at %u times: left behind %u times, up to %.2f m, with the arm %u times", g_hung.load(), g_named.load(), g_looks.exchange(0), g_again.exchange(0), g_far.exchange(0), g_with.exchange(0));
    }
    AcquireSRWLockExclusive(&g_reachlk); g_reach = r; ReleaseSRWLockExclusive(&g_reachlk);
    g_fore = (std::max)(-1.f, (std::min)(1.f, fore)); g_side = (std::max)(-1.f, (std::min)(1.f, side)); g_bendat = GetTickCount(); g_body_of.store(s, std::memory_order_release); return 1;
}

// ---- the fridge ----
// The hotel's fridge is one of the game's own: its script reads a sheet (what to show, from where, to be paid or not). The hotel's says
// "this shop's list, paid"; the one of a house says "what is kept at home". When the script sets such a fridge up it first asks for the
// physics of the furniture: at that moment the sheet is somewhere on its stack and not yet read. We change this one sheet, in memory:
// what is kept at home, nothing to pay, and what is taken leaves the storage. Any other sheet is only written down in the log.
// The fridge and the cupboard of a house show what is kept at home by themselves, but nothing ever leaves it: one flag is missing on their
// sheets, we add it. During a mission ("!" in message 7) and when the fridge is off, they get the game's own sheet back.
// The game shows a row of the storage by its name alone: the rows are given to the interface by three functions, where we write "x 2".
// Message 7: one line for each thing at home, "ITEM (hex) TAB how many", then "=ITEM" for a bottle in hand that
// can go back, or "+words" for a row with these words (the groceries of a box), "*ITEM TAB how many TAB name" for a drink the script keeps
// itself, one row each; answered at +0x30: the drink of the row that was picked last (0: another row), at +0x28: how many times such a fridge was set up, +0x2C: how many times "Put Back" was picked,
// and its top bit: the list is open. The top bit of +0x28: that last fridge is one of Homestead where we add nothing. The one line "-": every fridge is left as the game has it.
// Snacks: the game hides from a fridge what has no "keep it cool" tag, and never takes from your home what has the tag of the things that
// stand there for decoration. It asks for both tags through one function: while a fridge of ours is in use, we answer for what you keep.
// "Put Back" is one more row, the first of the list (the last in Homestead's), there while such a bottle is in hand. The game's script knows
// nothing of it: it only acts on the rows it has counted, so while ours is above them the numbers it gives and hears are one less. The
// interface tells the script what is picked through one function: when it is our row we note it, and the script is told "back" instead, a little later, so it closes the fridge as it always does.
static const Fn F_BODY = {0x04C15FC0, 0x0BEF5D03B6EBC651},
                F_ROWS[3] = {{0x044BFD00, 0x3D12B03B73A11760}, {0x044BFBC0, 0xD508CB8181F36F94}, {0x044CBB30, 0x0F8F552D681885A3}};  // insert, insert with a second line, change
static const Fn F_NAME = {0x037589B0, 0x2383CE86E9D52467};  // (0, name of a text, values): the text itself
static const Code C_WORDS = {0x17593B0, 0xABFD9B667F4ECDC5};  // (&result, words): a text of the game with these words
static const u64 R_WORDS = 0x6501820;  // text {.., +8 kind, +10 kind, +18 what it says}, which has the words at +10 and the name of the text at +28
struct Sheet { u32 source, more, tag, kind, a, b, price, flags, c; };  // +1A8 to +1C8
static const Sheet HOTEL = {0xB5CFE799, 0, 0, 0xE960744F, 0, 0, 0x7571C5E1, 0x000B2012, 0x200}, HOME = {0, 0, 0xC2973247, 0xE960744F, 0, 0, 0, 0x00002C83, 0x200},
                   HOUSE = {0, 0, 0xC2973247, 0xE960744F, 0, 0, 0, 0x00002883, 0x200},  // a house's own, already what is kept at home
                   CUPBOARD = {0, 0, 0x2DF9E0BF, 0xE960744F, 0, 0, 0, 0x00002883, 0x400};
static const u32 LEAVES = 0x400;  // flag: what is taken leaves the storage
static std::atomic<bool> g_mission{false}, g_cupboard{false};  // a mission is on; the list of a cupboard is open
static const Fn F_OPEN = {0x044C1310, 0x99E3B31A96BBCDB7}, F_CLEAR = {0x044BD260, 0x868B9264EC2C9BAA}, F_REMOVE = {0x044C2120, 0x88FE6F8BBBDA6E46}, F_CLOSE = {0x044BD8F0, 0x147BAA06E0592E15};  // the list: opened, emptied, one row less, closed
static const Code C_EVENT = {0x1B96760, 0x045AA609D2BDB0DE}, C_EVENT2 = {0x1B9676C, 0x00362B1FCE0CE94B};  // (all, page, what happened)
static const u32 W_PAGE = 0x26B62001, W_PICKED = 0xB841988C, W_SELECT = 0x45021B6F, W_BACK = 0x37418674, T_PUTBACK = 0x0E771170;  // the page "prompt_picker", its events, the game's words "Put Back"
static bool alike(const Sheet& s, const Sheet& w) { return s.source == w.source && s.tag == w.tag && s.kind == w.kind && s.price == w.price && s.flags == w.flags && s.c == w.c; }
static bool is_cupboard(Sheet s) { s.flags &= ~LEAVES; return alike(s, CUPBOARD); }
// A home with a cupboard: the snacks are in it, the drinks in the fridge, as the game has it. Without one, all of it is in the fridge.
// The furniture of a room lies side by side in the memory of the script, 0x200 apart (seen in game): a cupboard next to the fridge tells.
static std::atomic<bool> g_split{false};
static bool has_cupboard(u64 d) { for (int i = -8; i <= 8; i++) { Sheet s; if (i && peek((void*)(d + i * 0x200 + 0x1A8), &s, sizeof s) && is_cupboard(s)) return true; } return false; }
static bool pantry(u32 item) { return item == 0xD1AF50E3 || item == 0xF488EA4B; }  // of what the script keeps itself: Phat Chips, Maize Balls
static bool put(void* at, u32 v) { SIZE_T n = 0; return WriteProcessMemory(GetCurrentProcess(), at, &v, 4, &n) && n == 4; }
static std::atomic<bool> g_off{false}; static std::atomic<u32> g_fridges{0}; static std::atomic<DWORD> g_near{0};  // fridges set up; when the last one was, or its last row (0: long ago)
static SRWLOCK g_homelk = SRWLOCK_INIT; static std::map<u32, int> g_home;
static std::atomic<u32> g_backs{0}, g_hold{0}; static std::string g_line; struct Cold { u32 item; int n; std::string name; bool operator==(const Cold& o) const { return item == o.item && n == o.n && name == o.name; } };
static std::vector<Cold> g_cold;  // drinks the script keeps, under g_homelk
static std::vector<u32> g_own; static std::atomic<u32> g_drink{0}; static std::atomic<DWORD> g_taking{0};  // our rows, in order (0: the last one, "Put Back" or the groceries); the drink picked; when a fridge of ours was last used
// g_line: words of our row when nothing is in hand, under g_homelk
static std::atomic<bool> g_sheet{false}, g_shown{false};  // picked; in hand; a fridge was set up, its list is open
static std::atomic<int> g_rows{0}, g_ours{-1};  // rows of the list now; which is the first of ours (-1: none)
static std::atomic<int> g_wait{0};  // our row: 1 picked, 2 the list is gone, 3 "back" was said
// The rows go away with the list, without a word (seen in game): they are counted from the setting up of the fridge.
static Handler g_open = 0, g_clear = 0, g_remove = 0, g_close = 0; typedef u64 (*Event)(void*, u32, void*, u64); static Event g_event = 0;
static Handler g_body = 0, g_row[3] = {};
// Our row above the script's: there now; the functions that name a row by its number are all heard, so it can be. The list has two empty rows
// before its first: an insertion counts them, the other functions do not.
static std::atomic<bool> g_top{false}, g_can_top{false}, g_moved{false}; static const u32 TOP = 2;
static const Fn F_NUMBER[4] = {{0x044CBAE0, 0x9D63480FCE794239}, {0x044CBA30, 0x42233A4468AF2D55}, {0x044BED00, 0xD3F95347D3DD9734}, {0x044C2FB0, 0x2C6E0E183E98C78F}};  // (on or off, row), (label, row), (row): is it on?, (row): highlight it
static Handler g_number[4] = {};
// Homestead has fridges of its own: it opens the same list of the game, puts its free drinks in it and waits for the pick, with no script
// of the game behind. What you keep at home, and our row, come after its own; when one of those is picked, it hears "back" and shuts its
// door. It asks nobody else, so its list is known by who opens it, then by its first row, a beer in the player's language.
// Since its 0.3 it has groceries ("Stock the fridge"), kept where the game keeps yours, under names of its own. It counts the
// rows of its list and drops the list if there is one more. There our list takes the place of its own: yours first, then its three free
// drinks, which it still serves itself; its other rows never reach the game. It reads the list out of the game's memory with one function
// of Windows: when it reads this very list, it is told the number of rows it has put in. Only its own way to that function is changed, in
// memory, and only the number. If it does not work out twice in a row, its list is left alone, and the script is told that such a fridge is open.
static const wchar_t* g_guest_is = L"homestead.dll";
static std::atomic<int> g_guest{0};  // 1 its list is open, no row yet; 2 a fridge: our rows are in it; 3 a fridge: our list in place of its own
static std::atomic<int> g_counts{0};  // 0 not known yet (then we add nothing), 1 being looked at, 2 it counts its rows and is left alone, 3 it does not count, 4 it counts, and our list takes the place of its own
static std::atomic<bool> g_theirs{false};  // the last fridge that was opened is one where we add nothing
static bool has_words(HMODULE m, const char* w) {
    IMAGE_DOS_HEADER d; IMAGE_NT_HEADERS64 h; if (!peek(m, &d, sizeof d) || !peek((u8*)m + d.e_lfanew, &h, sizeof h)) return true;
    const size_t n = strlen(w), part = 1 << 16; std::string s(part + n, 0);
    for (size_t at = 0; at < h.OptionalHeader.SizeOfImage; at += part) {
        SIZE_T got = 0; ReadProcessMemory(GetCurrentProcess(), (u8*)m + at, &s[0], (std::min)(part + n, h.OptionalHeader.SizeOfImage - at), &got);
        if (std::string_view(s.data(), got).find(w) != std::string_view::npos) return true;
    }
    return false;
}
static const int FREE = 3; static const u32 L_SIZE = 0x264, L_ID = 0x20, L_ROWS = 0x16C, L_WHERE = 0x258;  // its free drinks; the game's list as it reads it: which one (-1: none yet), rows, where it stands
static std::atomic<int> g_put{0}, g_first{-1}, g_drinks{0}, g_base{-1}, g_heard{0}, g_misses{0}; static std::atomic<bool> g_alone{false};  // rows it has put in; where its drinks are, how many; what the game counts besides the rows; what it was told; lists dropped at once
static float g_where[3] = {}; typedef BOOL (WINAPI *Read)(HANDLE, LPCVOID, LPVOID, SIZE_T, SIZE_T*); static Read g_read = 0;
static void its_number(u8* l) {
    int id, n; float at[3]; memcpy(&id, l + L_ID, 4); memcpy(&n, l + L_ROWS, 4); memcpy(at, l + L_WHERE, 12);
    if (id == -1 || memcmp(at, g_where, 12)) return;
    if (g_base < 0) { const int more = n - g_rows; if (more < 0 || more > 8) { static int lines = 0; if (lines++ < 5) say("fridge: the game counts %d rows, we have %d", n, (int)g_rows); return; } g_base = more; say("fridge: Homestead counts %d rows, there are %d (and %d)", (int)g_put, (int)g_rows, more); }
    n = g_put + g_base; memcpy(l + L_ROWS, &n, 4);
}
static BOOL WINAPI my_read(HANDLE h, LPCVOID from, LPVOID to, SIZE_T n, SIZE_T* got) {
    const BOOL r = g_read(h, from, to, n, got); if (r && n == L_SIZE && g_guest == 3) its_number((u8*)to); return r;
}
static bool listen_reads(HMODULE m) {  // its own entry for this function, found by name
    IMAGE_DOS_HEADER d; IMAGE_NT_HEADERS64 h; u8* b = (u8*)m; if (!peek(b, &d, sizeof d) || !peek(b + d.e_lfanew, &h, sizeof h)) return false;
    const u32 at = h.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress; if (!at) return false;
    for (int i = 0; i < 500; i++) {
        IMAGE_IMPORT_DESCRIPTOR x; if (!peek(b + at + i * sizeof x, &x, sizeof x) || !x.FirstThunk) return false;
        for (u32 k = 0; x.OriginalFirstThunk && k < 5000; k++) {
            u64 t; char w[20] = {}; if (!peek(b + x.OriginalFirstThunk + k * 8, &t, 8) || !t) break;
            if (t >> 63 || !peek(b + t + 2, w, 18) || strcmp(w, "ReadProcessMemory")) continue;
            u64* slot = (u64*)(b + x.FirstThunk + k * 8); u64 now; if (!peek(slot, &now, 8) || !now) return false;
            if (now == (u64)&my_read) return true;
            DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
            g_read = (Read)now; InterlockedExchange64((LONG64*)slot, (LONG64)&my_read); VirtualProtect(slot, 8, old, &old); return true;
        }
    }
    return false;
}
static void look_at_guest() {  // once, away from the game's own thread: it is a big file
    if (g_counts) return;
    HMODULE m = GetModuleHandleW(g_guest_is); if (!m) return;
    g_counts = 1; HANDLE t = CreateThread(0, 0, [](LPVOID p) -> DWORD { const bool c = has_words((HMODULE)p, "Stock the fridge"), ours = c && listen_reads((HMODULE)p); g_counts = ours ? 4 : c ? 2 : 3; say(ours ? "fridge: Homestead is here, our list takes the place of its own" : c ? "fridge: Homestead is here, it has your groceries by itself" : "fridge: Homestead is here, an older one: we add your groceries to its list"); return 0; }, m, 0, 0);
    if (t) CloseHandle(t); else g_counts = 0;
}
static std::map<u32, std::string> g_names;  // of what is at home, told by the script, under g_homelk
static bool from_guest(void* back) {
    HMODULE m = 0; wchar_t p[MAX_PATH]; if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)back, &m)) return false;
    const DWORD n = GetModuleFileNameW(m, p, MAX_PATH); if (!n || n >= MAX_PATH) return false;
    const wchar_t* s = wcsrchr(p, L'\\'); return !_wcsicmp(s ? s + 1 : p, g_guest_is);
}
static bool is_beer(const char* w) {
    static const char* const all[] = {u8"Beer", u8"Bière", u8"Bier", u8"Birra", u8"Cerveza", u8"Cerveja", u8"Piwo", u8"Пиво", u8"ビール", u8"맥주", u8"啤酒"};
    for (const char* b : all) if (!strcmp(w, b)) return true;
    return false;
}

static void sheet(u64 cells) {  // cells: where the arguments are, above the caller's own on the same stack
    static int lines = 0; u64 st[256];
    if ((cells & 7) || !peek((void*)(cells - sizeof st), st, sizeof st)) return;
    for (int i = 255; i >= 0; i--) {
        u64 d; Sheet s; if ((st[i] & 7) || st[i] < 0x10000 || st[i] >> 47 || !peek((void*)(st[i] + 8), &d, 8) || (d & 7) || d < 0x10000 || d >> 47 || !peek((void*)(d + 0x1A8), &s, sizeof s) || s.kind != HOTEL.kind) continue;
        const bool hotel = alike(s, HOTEL), house = alike(s, HOUSE), cupboard = is_cupboard(s), ours = house || cupboard || alike(s, HOME); u64 h[2] = {}; peek((void*)d, h, 16);
        if (lines < 60) { lines++; say("fridge: sheet %llX, %d cells down, starts %llX %llX: source %08X tag %08X price %08X flags %08X%s", d, 256 - i, h[0], h[1], s.source, s.tag, s.price, s.flags, hotel ? ", the hotel's" : house ? ", a house's" : cupboard ? ", a cupboard" : ours ? ", already ours" : ", left alone"); }
        if (!hotel && !ours) return;
        static std::map<u64, bool> ours_once;  // sheets changed here, true: a house's; the script keeps them as long as the room is there (seen in game)
        const auto it = ours_once.find(d); const bool changed = it != ours_once.end() && s.flags == HOME.flags, home = changed && it->second;
        if (home && (g_off || g_mission)) {
            if (put((void*)(d + 0x1C4), HOUSE.flags)) { ours_once.erase(it); say(g_off ? "fridge: turned off, the house's again" : "fridge: a mission is on, the house's again"); }
        } else if (s.flags == HOUSE.flags && !g_off && !g_mission) {
            const bool ok = put((void*)(d + 0x1C4), HOUSE.flags | LEAVES); if (ok) ours_once[d] = true;
            say(ok ? "fridge: what is taken now leaves this home" : "fridge: the house's sheet cannot be written, nothing leaves it");
        }
        if (g_off) {
            if (!changed || home) { say("fridge: turned off, left as it is"); return; }
            const bool ok = put((void*)(d + 0x1A8), HOTEL.source) && put((void*)(d + 0x1B0), HOTEL.tag) && put((void*)(d + 0x1C0), HOTEL.price) && put((void*)(d + 0x1C4), HOTEL.flags);
            if (ok) ours_once.erase(d); say(ok ? "fridge: turned off, the hotel's again" : "fridge: turned off, but the sheet cannot be written"); return;
        }
        if (hotel) {
            const bool ok = put((void*)(d + 0x1C4), HOME.flags) && put((void*)(d + 0x1A8), 0) && put((void*)(d + 0x1B0), HOME.tag) && put((void*)(d + 0x1C0), 0);
            if (!ok) { put((void*)(d + 0x1A8), HOTEL.source); put((void*)(d + 0x1B0), 0); put((void*)(d + 0x1C0), HOTEL.price); put((void*)(d + 0x1C4), HOTEL.flags); }  // all of it, or nothing
            say(ok ? "fridge: now shows what is kept at home" : "fridge: the sheet cannot be written, it stays the hotel's"); if (!ok) return; ours_once[d] = false;
        }
        g_rows = 0; g_ours = -1; g_top = false; g_shown = false; g_sheet = true; g_cupboard = cupboard; g_wait = 0; g_near = GetTickCount() | 1; g_taking = GetTickCount() | 1;
        if (cupboard) return;  // the script only knows fridges: not counted
        { const auto was = ours_once.find(d); const bool split = (house || (was != ours_once.end() && was->second)) && has_cupboard(d); if (g_split.exchange(split) != split) say(split ? "fridge: this home has a cupboard, the snacks are in it" : "fridge: no cupboard here, all of it is in the fridge"); }
        g_theirs = false; g_fridges++; listen_body(); return;
    }
}
static void my_body(void* ctx) {
    u64 cells; int how; if (peek((u8*)ctx + 0x10, &how, 4) && how >= 0 && peek(ctx, &cells, 8)) sheet(cells);
    g_body(ctx);
}
static u64 words_of_game(const char* w) {
    __try { u64 t = 0; ((void (*)(u64*, const char*))(g_game + C_WORDS.rva))(&t, w); return t; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int words(u64 text, char* w, u32* name) {  // the words of a text of the game, at most 200; 0 if it is not one
    u64 o[4], e[6]; if (!text || !peek((void*)text, o, 32) || o[1] != (u64)g_game + R_WORDS || !peek((void*)o[3], e, 48)) return 0;
    int n = 0; while (n < 200 && peek((void*)(e[2] + n), w + n, 1) && w[n]) n++;
    w[n] = 0; if (name) *name = (u32)e[5]; return n < 200 ? n : 0;
}
static const std::string& name_of(u32 k) {  // the game's words for a text, in the player's language; "\n" when it has none
    static std::map<u32, std::string> names; std::string& s = names[k];
    if (s.empty()) { u64 a[4] = {0, k, 0, 0}, r[2] = {}; char t[208]; if (ask_game(F_NAME, a, r) && words(r[0], t, 0)) s = t; else s = "\n"; say("fridge: %08X is \"%s\"", k, s == "\n" ? "" : s.c_str()); }
    return s;
}
// Some products have small pictures before their name, in a longer text: it is then known by its end, " Rainé Water".
static u32 ends_with(const char* w, int n) {
    std::vector<u32> all; u32 best = 0; size_t len = 0;
    AcquireSRWLockShared(&g_homelk); for (auto& h : g_home) all.push_back(h.first); ReleaseSRWLockShared(&g_homelk);
    for (u32 k : all) {
        const std::string& s = name_of(k);
        if (s.size() > len && s.size() < (size_t)n && w[n - s.size() - 1] == ' ' && !strcmp(w + n - s.size(), s.c_str())) { best = k; len = s.size(); }
    }
    return best;
}
static void row(void* ctx) {
    const DWORD near_t = g_near; if (!near_t || (int)(GetTickCount() - near_t) > 20000) return;  // signed: near_t can be 1 ms ahead
    u64 cells, text; int how; char w[256]; u32 name = 0;
    if (!peek((u8*)ctx + 0x10, &how, 4) || how < 0 || !peek(ctx, &cells, 8) || !peek((void*)cells, &text, 8)) return;
    const int n = words(text, w, &name); if (!n) return;
    auto at_home_of = [](u32 k) { AcquireSRWLockShared(&g_homelk); auto it = g_home.find(k); const int q = it == g_home.end() ? 0 : it->second; ReleaseSRWLockShared(&g_homelk); return q; };
    int many = at_home_of(name); if (!many) if (const u32 k = ends_with(w, n)) many = at_home_of(k);
    static int lines = 0; if (lines < 80) { lines++; say("fridge: row \"%s\", text %08X, %d at home", w, name, many); }
    if (many < 1) return;
    snprintf(w + n, sizeof w - n, " x%d", many);
    if (const u64 t = words_of_game(w)) { *(u64*)cells = t; g_near = GetTickCount() | 1; }
}
static bool real_call(void* ctx, u64* cells = 0) { u64 c; int how; if (!peek((u8*)ctx + 0x10, &how, 4) || how < 0 || !peek(ctx, &c, 8)) return false; if (cells) *cells = c; return true; }
static bool ask_list(Handler to, u64* cells) {  // the game's own function, past our ear
    u64 r[2] = {}; struct { u64* cells; u64* back; int how; u32 pad; u64 more[5]; } c = {cells, r, 0};
    __try { to(&c); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static std::string our_line() { AcquireSRWLockShared(&g_homelk); std::string s = g_line; ReleaseSRWLockShared(&g_homelk); return s; }
static bool our_line(const std::string& s) { AcquireSRWLockExclusive(&g_homelk); const bool other = g_line != s; g_line = s; ReleaseSRWLockExclusive(&g_homelk); return other; }
static bool one_more(const std::string& line, u32 what) {
    const u64 t = words_of_game(line.c_str()); if (!t) return false;
    if (!what && !g_guest && g_can_top) {
        u64 a[5] = {t, 1, 1, 1, TOP}; if (!ask_list(g_row[0], a)) { say("fridge: our row was refused"); return false; }
        g_top = true; if (g_ours >= 0) g_ours++;
        g_rows++; say("fridge: the first row is ours: %s", line.c_str()); return true;
    }
    u64 a[5] = {t, 1, 1, 1, 0xFFFFFFFFu}; if (!ask_list(g_row[0], a)) { say("fridge: our row was refused"); return false; }
    if (g_ours < 0) { g_ours = (int)g_rows; g_own.clear(); }
    g_own.push_back(what); g_rows++; say("fridge: row %d is ours: %s", g_rows - 1, line.c_str()); return true;
}
static void add_ours() {
    if (g_ours >= 0 || g_top) return;
    AcquireSRWLockShared(&g_homelk); const std::vector<Cold> cold = g_cold; ReleaseSRWLockShared(&g_homelk);
    if (g_guest >= 2) {  // the game's own fridges show these by themselves
        AcquireSRWLockShared(&g_homelk); const std::map<u32, int> home = g_home; const std::map<u32, std::string> names = g_names; ReleaseSRWLockShared(&g_homelk);
        for (auto& h : home) { std::string w = name_of(h.first); if (w == "\n") { auto it = names.find(h.first); if (it == names.end()) continue; w = it->second; } if (!one_more(w + " x" + std::to_string(h.second), h.first)) return; }
    }
    const bool cupboard = g_cupboard && !g_guest;
    for (const Cold& c : cold) { if (!g_guest && (cupboard || g_split) && pantry(c.item) != cupboard) continue; const std::string& own = name_of(c.item); if (!one_more((own == "\n" ? c.name : own) + " x" + std::to_string(c.n), c.item)) return; }
    if (cupboard) return;  // things are put away at the fridge
    const u32 item = g_hold; std::string line = our_line(); if (!item && line.empty()) return;
    const std::string &back = name_of(T_PUTBACK); if (item) { const std::string& what = name_of(item); if (what == "\n") return; line = (back == "\n" ? std::string("Put Back") : back) + " " + what; }  // the game has these words, but not always loaded here (seen in game)
    one_more(line, 0);
}
static void drop_ours() {
    if (g_top.exchange(false)) { u64 a[1] = {0}; if (ask_list(g_remove, a)) { g_rows--; if (g_ours >= 0) g_ours--; } }
    const int at = g_ours.exchange(-1); if (at < 0) return;
    for (int i = (int)g_own.size() - 1; i >= 0; i--) { u64 a[1] = {(u32)(at + i)}; if (ask_list(g_remove, a)) { g_rows--; if (g_guest == 3 && at < g_first) g_first--; } }
    g_own.clear();
}
// Homestead writes a text its own way: its words can be at another place of the inner part than the game's.
static bool first_is_beer(void* ctx) {
    u64 cells, text, o[4], e[3]; if (!real_call(ctx, &cells) || !peek((void*)cells, &text, 8) || !text || !peek((void*)text, o, 32) || !o[3]) return false;
    char w[24] = {};
    for (int i = 0; i < 3; i++) {
        if (!peek((void*)(o[3] + i * 8), &e[i], 8) || e[i] < 0x10000 || e[i] >> 47) continue;
        int n = 0; while (n < 23 && peek((void*)(e[i] + n), w + n, 1) && w[n]) n++;
        w[n] = 0; if (n < 23 && is_beer(w)) return true;
    }
    return false;
}
// The script names one of its rows: with ours above, it is the next one.
static void below_top(void* ctx, int cell, Handler to) {
    u64 cells; int at = -1; const bool on = g_top && real_call(ctx, &cells) && peek((u8*)cells + cell * 8, &at, 4) && at >= 0 && put((u8*)cells + cell * 8, at + 1);
    to(ctx); if (on) put((u8*)cells + cell * 8, at);
}
static void my_state(void* ctx) { below_top(ctx, 1, g_number[0]); }
static void my_label(void* ctx) { below_top(ctx, 1, g_number[1]); }
static void my_is_on(void* ctx) { below_top(ctx, 0, g_number[2]); }
static void my_light(void* ctx) {  // its first row, before the player has moved: ours then has the light
    u64 cells; int at = 0; if (real_call(ctx, &cells) && peek((void*)cells, &at, 4) && (at > 0 || g_moved)) below_top(ctx, 0, g_number[3]); else g_number[3](ctx);
}
template <int I> static void my_row(void* ctx) {
    const bool more = I < 2 && real_call(ctx);
    if (more && g_guest == 1 && g_counts == 4 && first_is_beer(ctx)) {
        g_guest = 3; g_put = 0; g_first = -1; g_drinks = 0; g_base = -1; g_heard = 0; g_shown = true; g_theirs = false; g_fridges++; say("fridge: Homestead's, our list in place of its own");
        add_ours();  // its free drinks never run out: they are only left to those who have nothing at home
        g_alone = std::any_of(g_own.begin(), g_own.end(), [](u32 item) { return item != 0; });
    }
    if (more && g_guest == 3 && from_guest(_ReturnAddress())) {
        if (g_put++ >= FREE || g_alone) return;  // it asks for no answer
        if (g_first < 0) g_first = (int)g_rows;
        g_row[I](ctx); g_rows++; g_drinks++; return;
    }
    if (more) drop_ours();  // ours stays the last: the script counts its own from 0
    if (more && g_guest == 1) {
        const bool beer = first_is_beer(ctx), add = g_counts == 3; g_guest = beer && add ? 2 : 0; if (beer) { g_shown = add; g_theirs = !add; g_fridges++; }
        say(beer && !add ? "fridge: Homestead's, its own list is left as it is" : beer ? "fridge: Homestead's, what is kept at home comes after its drinks" : "list: Homestead's, not a fridge we know");
    }
    if (!g_guest) row(ctx); if (I == 2) { below_top(ctx, 1, g_row[2]); return; } g_row[I](ctx); if (more) { g_rows++; if (g_shown) add_ours(); }
}
static void my_clear(void* ctx) { if (real_call(ctx)) { g_rows = 0; g_ours = -1; g_top = false; } g_clear(ctx); }
static void my_remove(void* ctx) {
    u64 cells; u32 at; const bool top = g_top; if (real_call(ctx, &cells) && peek((void*)cells, &at, 4) && (int)at >= 0 && (int)(at += top) < g_rows) { g_rows--; if ((int)at < g_ours) g_ours--; else if (g_ours >= 0 && at - g_ours < g_own.size()) { g_own.erase(g_own.begin() + (at - g_ours)); if (g_own.empty()) g_ours = -1; } }
    if (top) below_top(ctx, 0, g_remove); else g_remove(ctx);
}
static void my_open(void* ctx) { if (real_call(ctx)) { drop_ours(); g_moved = false; g_shown = g_sheet.exchange(false); g_guest = !g_shown && !g_off && from_guest(_ReturnAddress()) ? 1 : 0; if (g_guest) { g_rows = 0; g_ours = -1; g_wait = 0; u64 cells; if (real_call(ctx, &cells)) peek((void*)cells, g_where, 12); } if (g_shown && g_rows > 0) add_ours(); } g_open(ctx); }
// Our row is picked: the script is not told "back" at once, or it shuts the door while the arm is still on its way (seen in game). What
// happened is kept, the list goes away as when a bottle is taken, and the script hears "back" once the bottle is on its shelf (message 8, 2).
struct Late { void* all; u32 e[6]; }; static Late g_late = {};
static std::atomic<DWORD> g_waitat{0}; static int g_said = 0; static const DWORD LONGEST = 15000;
static u64 tell_event(void* all, void* e) { __try { return g_event(all, W_PAGE, e, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { return 99; } }
static void shut_list() { if (g_wait != 1) return; g_wait = 2; if (g_guest != 3 || !g_alone) drop_ours(); /* else the list would be empty */ g_shown = false; if (g_guest) return; /* without its list, it would shut the door at once */ g_rows = 0; u64 a[1] = {}; if (!ask_list(g_close, a)) say("fridge: its list would not close"); }
static u32 send_back() {  // 0 nobody waits, 1 said, 2 the script shuts the fridge, 3 it does not listen
    const int w = g_wait; if (!w) return 0;
    if (w == 3 && GetTickCount() - g_waitat < 300) return 1;
    if (w == 3 && g_said >= 3) { g_wait = 0; say("fridge: the script does not listen"); return 3; }
    shut_list(); if (w != 3) g_said = 0; g_said++; g_waitat = GetTickCount(); g_wait = 3; Late l = g_late; if (g_guest) l.e[1] = 1; /* the row Homestead expects with "back" */ const u64 r = tell_event(l.all, l.e);
    say("fridge: told \"back\" to the script (%llu)%s", r, g_wait ? "" : ", it shuts the fridge"); return g_wait ? 1 : 2;
}
static void my_close(void* ctx) { if (real_call(ctx)) {
        if (g_guest == 3 && from_guest(_ReturnAddress())) { if (g_heard || g_wait) g_misses = 0; else if (++g_misses >= 2) { g_counts = 2; say("fridge: Homestead does not take our list, it keeps its own"); } else say("fridge: Homestead shut its list by itself"); }
        drop_ours(); g_shown = false; g_cupboard = false; g_rows = 0; g_wait = 0; g_guest = 0; } g_close(ctx); }
struct Happened { u32 name; int row; u32 how; u32 rest[3]; };  // rows count from 2
static u64 ours_picked(void* all, u32 page, Happened* p, u32 drink, u64 more) {
    Happened& e = *p; e.how = W_BACK;
    if (!drink) { const u32 held = g_hold.exchange(0); const bool said = our_line(""); if (g_guest && !held && !said) e.row = 1; if (!held && !said) return g_event(all, page, &e, more); }
    g_drink = drink;
    g_late.all = all; memcpy(g_late.e, &e, sizeof e); g_waitat = GetTickCount(); g_wait = 1; g_backs++; say("fridge: our row picked (%08X)", drink); return 2;  // 2: what the game's own script answers
}
static u64 my_event(void* all, u32 page, void* what, u64 more) {
    Happened e;
    if (page != W_PAGE || !peek(what, &e, sizeof e)) return g_event(all, page, what, more);
    if (g_shown || g_wait || g_cupboard) g_taking = GetTickCount() | 1;
    static std::atomic<int> lines{0}; if ((e.name == W_PICKED || g_ours >= 0) && lines < 60) { lines++; say("list: event %08X, row %d, %08X; %d rows, ours %d, waiting %d", e.name, e.row - 2, e.how, (int)g_rows, (int)g_ours, (int)g_wait); }
    if (g_wait == 1 || g_wait == 2) {  // the arm is on its way: only the player's own "back" goes through
        if (GetTickCount() - g_waitat < LONGEST && !(e.name == W_PICKED && e.how == W_BACK)) return 2;
        g_wait = 0;
    }
    const bool top = g_top && e.row >= 2; const int row = e.row - 2; if (row > 0) g_moved = true;
    if (top) e.row = row ? e.row - 1 : g_rows + 1;  // for the script: its own numbers; ours is one after all of its rows
    if (top && !row && e.name == W_PICKED && e.how == W_SELECT) return ours_picked(all, page, &e, 0, more);
    if (e.name != W_PICKED || e.how != W_SELECT || g_ours < 0 || (u32)(row - g_ours) >= g_own.size()) {
        if (g_guest != 3) return g_event(all, page, top ? (void*)&e : what, more);
        if (e.name == W_PICKED) g_heard = 1;
        if (e.row >= 2) { const int its = e.row - 2 - g_first; e.row = its >= 0 && its < g_drinks ? its + 2 : 2; }  // its drinks have the numbers it knows; over a row of ours, any of them
        return g_event(all, page, &e, more);
    }
    return ours_picked(all, page, &e, g_own[row - g_ours], more);
}
static void at_home(const char* s, u32 n) {
    g_off = n == 1 && *s == '-'; look_at_guest(); bool mission = false;
    std::map<u32, int> m; std::map<u32, std::string> names; const std::string t(s, n); u32 hold = 0; std::string line; std::vector<Cold> cold;
    for (size_t i = 0; i < t.size();) { size_t e = t.find('\n', i); if (e == std::string::npos) e = t.size(); u32 k; int q; if (t[i] == '=' && sscanf(t.substr(i + 1, 8).c_str(), "%x", &k) == 1) hold = k; else if (t[i] == '!') mission = true; else if (t[i] == '+') line = t.substr(i + 1, (std::min)(e - i - 1, (size_t)100)); else if (t[i] == '*') { const std::string l = t.substr(i + 1, (std::min)(e - i - 1, (size_t)100)); const size_t two = l.find('\t', 9); if (sscanf(l.c_str(), "%8x\t%d", &k, &q) == 2 && k && q > 0 && two != std::string::npos && cold.size() < 12) cold.push_back({k, q, l.substr(two + 1)}); }
        else if (sscanf(t.substr(i, e - i).c_str(), "%x\t%d", &k, &q) == 2 && q > 0) { m[k] = q; const std::string l = t.substr(i, (std::min)(e - i, (size_t)100)); const size_t two = l.find('\t', 9); if (two != std::string::npos && two + 1 < l.size()) names[k] = l.substr(two + 1); } i = e + 1; }
    AcquireSRWLockExclusive(&g_homelk); const bool colder = !(g_cold == cold) || (g_guest >= 2 && g_home != m); g_home.swap(m); g_names.swap(names); g_cold.swap(cold); ReleaseSRWLockExclusive(&g_homelk);
    const bool nothing = [&] { AcquireSRWLockShared(&g_homelk); const bool r = g_home.empty() && g_cold.empty(); ReleaseSRWLockShared(&g_homelk); return r; }();
    g_mission = mission; shut_list();
    if (hold) line.clear();
    const bool other = our_line(line); if (g_hold.exchange(hold) != hold || other || colder || (!hold && line.empty() && (g_top || (g_ours >= 0 && !g_own.empty() && !g_own.back())))) { if (g_guest == 3 && g_alone && (!g_shown || nothing)) return; drop_ours(); if (g_shown) add_ours(); }  // the open list follows the hand
}
// ---- what a fridge shows, and what it gives away ----
static const Fn F_TAG = {0x03E8CA90, 0xA52A97A900A04A9F};  // (item, tag, 0): has it this tag?
static const u32 T_COOL = 0xC2973247, T_STAYS = 0x11B4E26F;
static const u32 SNACKS[] = {0x016F1802, 0x2BEDA44A, 0x306775F6, 0x590FF684, 0xB34B51F9, 0xC2AF49A0, 0xE4679774, 0xFB46C2FD};
static Handler g_tag = 0;
static void my_tag(void* ctx) {
    const DWORD t = g_taking; u64 cells, back; u32 item = 0, tag = 0;
    bool ours = t && (int)(GetTickCount() - t) < 20000 && real_call(ctx, &cells) && peek((void*)(cells + 8), &tag, 4) && (tag == T_COOL || tag == T_STAYS) && peek((void*)cells, &item, 4);
    if (ours && tag == T_COOL) ours = (!g_split || item == 0xB34B51F9) && std::find(std::begin(SNACKS), std::end(SNACKS), item) != std::end(SNACKS);
    if (ours) { AcquireSRWLockShared(&g_homelk); ours = g_home.count(item) != 0; ReleaseSRWLockShared(&g_homelk); }
    g_tag(ctx);
    if (!ours || !peek((u8*)ctx + 8, &back, 8) || !back) return;
    static int lines = 0; if (lines < 40 && (*(u64*)back != 0) != (tag == T_COOL)) { lines++; say("fridge: %08X %s", item, tag == T_COOL ? "is shown too" : "leaves your home when taken"); }
    *(u64*)back = tag == T_COOL;
}
static void listen_tags() {
    if (!is_there(F_TAG)) { say("fridge: the question of the tags is not where it should be, no snacks in it"); return; }
    MH_STATUS s = MH_CreateHook(g_game + F_TAG.rva, (void*)my_tag, (void**)&g_tag); if (s == MH_OK) s = MH_EnableHook(g_game + F_TAG.rva);
    say("fridge: listening to the question of the tags (%s)", MH_StatusToString(s));
}
static void listen_fridge() {
    if (!is_there(F_NAME) || !is_there(F_BODY) || !is_there(F_ROWS[0]) || !is_there(F_ROWS[1]) || !is_there(F_ROWS[2]) || !same(C_WORDS)) { say("fridge: the game's functions are not where they should be, it is left alone"); return; }
    Handler to[4] = {my_row<0>, my_row<1>, my_row<2>, my_body}; Handler* old[4] = {&g_row[0], &g_row[1], &g_row[2], &g_body}; MH_STATUS s = MH_OK;
    for (int i = 0; i < 4 && s == MH_OK; i++) { void* at = g_game + (i < 3 ? F_ROWS[i] : F_BODY).rva; s = MH_CreateHook(at, (void*)to[i], (void**)old[i]); if (s == MH_OK) s = MH_EnableHook(at); }  // the sheet last: no fridge of ours without its rows
    say("fridge: listening to the game setting one up (%s)", MH_StatusToString(s)); if (s != MH_OK) return;
    if (!is_there(F_OPEN) || !is_there(F_CLEAR) || !is_there(F_REMOVE) || !is_there(F_CLOSE) || !same(C_EVENT) || !same(C_EVENT2)) { say("fridge: the list's functions are not where they should be, nothing can be put back"); return; }
    void *what[5] = {(void*)my_event, (void*)my_clear, (void*)my_remove, (void*)my_close, (void*)my_open}, **was[5] = {(void**)&g_event, (void**)&g_clear, (void**)&g_remove, (void**)&g_close, (void**)&g_open}; const u64 at[5] = {C_EVENT.rva, F_CLEAR.rva, F_REMOVE.rva, F_CLOSE.rva, F_OPEN.rva};
    for (int i = 0; i < 5 && s == MH_OK; i++) { s = MH_CreateHook(g_game + at[i], what[i], was[i]); if (s == MH_OK) s = MH_EnableHook(g_game + at[i]); }  // the opening last: no row of ours unless the rest is heard
    say("fridge: \"Put Back\" can be shown (%s)", MH_StatusToString(s)); if (s != MH_OK) return;
    Handler of[4] = {my_state, my_label, my_is_on, my_light};
    for (int i = 0; i < 4 && s == MH_OK; i++) { if (!is_there(F_NUMBER[i])) { s = MH_ERROR_FUNCTION_NOT_FOUND; break; } void* at = g_game + F_NUMBER[i].rva; s = MH_CreateHook(at, (void*)of[i], (void**)&g_number[i]); if (s == MH_OK) s = MH_EnableHook(at); }
    g_can_top = s == MH_OK; say("fridge: our row %s (%s)", g_can_top ? "comes first" : "stays the last", MH_StatusToString(s));
}

// ---- the controllers ----
// All those Windows sees, together: the first one can be a controller nobody holds, left there by a tool that makes them.
// The buttons are XInput's; then 0x10000 and 0x20000 the triggers, 0x40000 to 0x200000 the left stick (up, down, left, right), 0x400000 the right one.
typedef DWORD(WINAPI* PadState)(DWORD, XINPUT_STATE*);
static u32 pads(PadState get, ULONGLONG now) {
    static ULONGLONG next[4] = {}; u32 all = 0; if (!get) return 0;
    for (DWORD i = 0; i < 4; i++) {
        if (now < next[i]) continue;
        XINPUT_STATE s = {}; if (get(i, &s) != ERROR_SUCCESS) { next[i] = now + 1000 + i * 50; continue; }  // asking for one that is not there is slow
        const XINPUT_GAMEPAD& g = s.Gamepad; const int far_ = 19660; all |= g.wButtons;  // 0.6 of the way, as VISE's menus
        if (g.bLeftTrigger > 30) all |= 0x10000; if (g.bRightTrigger > 30) all |= 0x20000;
        if (g.sThumbLY > far_) all |= 0x40000; if (g.sThumbLY < -far_) all |= 0x80000; if (g.sThumbLX < -far_) all |= 0x100000; if (g.sThumbLX > far_) all |= 0x200000;
        if (g.sThumbRX > far_ || g.sThumbRX < -far_ || g.sThumbRY > far_ || g.sThumbRY < -far_) all |= 0x400000;
    }
    return all;
}
static PadState pad_reader() {  // the one the game has loaded
    static PadState get = 0; static ULONGLONG next = 0; const ULONGLONG now = GetTickCount64();
    if (!get && now >= next) { next = now + 1000; if (HMODULE m = GetModuleHandleW(L"xinput1_4.dll")) get = (PadState)GetProcAddress(m, "XInputGetState"); }
    return get;
}

// ---- the script's messages ----
// A Luau buffer: "EATMESC1", u32 what (1 hello, 2 page, 3 close, 4 road, 5 item, 6 storage, 7 at home, 8 putting back, 9 the controllers), u32 length, then what the plugin answers at +0x18 (version, copies,
// state, page number), zeros at +0x28, and the page's lines from +0x30. Without this plugin the game reads an empty text there.
static bool take(u8* p) {
    u32 h[4]; if (!peek(p, h, 16) || memcmp(h, "EATMESC1", 8)) return false;
    const u32 what = h[2], n = h[3]; g_last = GetTickCount();
    if (what == 2 && n && n < 200000) {
        AcquireSRWLockExclusive(&g_textlk); g_text.assign((const char*)p + 0x30, n); g_textno++;
        if (!g_want) { g_from = g_textno; g_want = true; }
        ReleaseSRWLockExclusive(&g_textlk); SetEvent(g_wake);
    } else if (what == 3) { if (g_want.exchange(false)) SetEvent(g_wake); }
    else if (what == 4 && n == 0x50) road(p);
    else if (what == 5 && n == 0x14) item(p);
    else if (what == 6 && n == 0x2C) store(p);
    else if (what == 7 && n < 8000) { at_home((const char*)p + 0x30, n); const u32 f[2] = {g_fridges | (g_theirs ? 0x80000000u : 0), g_backs | (g_shown ? 0x80000000u : 0)}; memcpy(p + 0x28, f, 8); if (n >= 4) { const u32 d = g_drink; memcpy(p + 0x30, &d, 4); } }
    else if (what == 8 && n == 0x50) {
        u32 how; float v[3]; Reach r; memcpy(&how, p + 0x30, 4); memcpy(v, p + 0x34, 12); alignas(16) u64 ped[2]; memcpy(ped, p + 0x40, 16); r.k = v[2]; memcpy(&r.arm, p + 0x58, 28); memcpy(&r.fx, p + 0x78, 8);
        if (how == 1) listen_body();  // asked for in a store, no fridge set up yet
        const u32 a[2] = {how == 1 ? bend(ped, v[0], v[1], r) : how == 2 ? send_back() : 0, g_bent}; memcpy(p + 0x50, a, 8); const float left = g_left; memcpy(p + 0x74, &left, 4);
    }
    else if (what == 9 && n == 4) { const u32 b = pads(pad_reader(), GetTickCount64()); memcpy(p + 0x30, &b, 4); }
    if (!g_hello.exchange(true)) SetEvent(g_wake);
    u32 r[4] = {(u32)VERSION, g_copies, g_state, g_pageno}; memcpy(p + 0x18, r, 16);
    return true;
}
static Handler g_print = 0;
static void my_print(void* ctx) {  // ctx: +0 the cells, +0x10 how it is called (negative: only asked for its name)
    u64 cells, first; int how;
    if (peek((u8*)ctx + 0x10, &how, 4) && how >= 0 && peek(ctx, &cells, 8) && peek((void*)cells, &first, 8) && first && take((u8*)first)) return;
    g_print(ctx);
}
static const u64 R_PRINT = 0x3CCFDD0;  // the game's _PRINTSTRING, 0x5B0F1F5A271C2DD5
static bool listen(u8* game) {
    g_game = game;
    u8 q[16]; if (!peek(game + R_PRINT, q, 16) || sum_of(q, 16) != 0xFCC3A5EB8F8282B6) { say("the game's code is not as expected (other version, or another mod): nothing is changed"); return false; }
    MH_STATUS s = MH_CreateHook(game + R_PRINT, (void*)my_print, (void**)&g_print); if (s == MH_OK) s = MH_EnableHook(game + R_PRINT);
    if (s != MH_OK) { say("the script cannot be heard (%s): nothing is changed", MH_StatusToString(s)); return false; }
    say("listening to the script"); listen_bag(); listen_items(); listen_fridge(); listen_tags(); return true;
}

// ---- the drawing thread ----
static void report() {  // what was seen while the page was open
    AcquireSRWLockExclusive(&g_seenlk);
    say("page closed: %u copies so far, page %u, %d kinds of change seen", g_copies.load(), g_pageno, g_nseen);
    for (int i = 0; i < g_nseen; i++) { const Seen& q = g_seen[i]; say("  %s image %p, %u x %u, format %d, %d levels, list %d: layout %d -> %d, %u times", q.ours ? "page put on" : "only seen", q.tex, q.w, q.h, q.fmt, q.mips, q.list, q.from, q.to, q.n); }
    g_nseen = 0; ReleaseSRWLockExclusive(&g_seenlk);
}
static bool paint_newest(Painter& p) {
    static u32 done = 0; static std::vector<u8> out; std::string t; u32 no;
    AcquireSRWLockShared(&g_textlk); no = g_textno; if (no != done) t = g_text; ReleaseSRWLockShared(&g_textlk);
    if (no == done) return false; done = no;
    if (!p.draw(std::move(t), out)) return true;
    AcquireSRWLockExclusive(&g_pagelk); g_page.swap(out); g_pageno++; g_drawn = no; ReleaseSRWLockExclusive(&g_pagelk);
    return true;
}
static void draw_forever() {
    Painter p; bool can = false, shown = false;
    WaitForSingleObject(g_wake, INFINITE);
    can = p.start(); if (can && watch_d3d12()) g_state |= 1; else { g_state |= 4; return; }
    for (;;) {
        while (paint_newest(p)) {}
        if (g_want && !shown) { shown = true; say("page open"); }
        if (!g_want && shown) { shown = false; report(); }
        WaitForSingleObject(g_wake, 1000);
    }
}

#ifndef BENCH
static DWORD WINAPI worker(LPVOID) {
    u8* game = 0;
    for (int t = 0; t < 6000 && !game; t++) {
        if (HMODULE v = GetModuleHandleW(L"ViceHook.dll")) if (void* (*g)() = (void* (*)())GetProcAddress(v, "getGameBase")) game = (u8*)g();
        if (!game) Sleep(50);
    }
    if (!game) { say("ViceHook.dll (getGameBase) not found: nothing is changed"); return 0; }
    if (MH_Initialize() == MH_OK && listen(game)) draw_forever();
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID) {
    if (r == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        char m[64]; snprintf(m, sizeof m, "Local\\eatme-screen-%lu", GetCurrentProcessId());
        if (!CreateMutexA(0, TRUE, m) || GetLastError() == ERROR_ALREADY_EXISTS) return TRUE;  // already loaded
        GetModuleFileNameA(h, g_log, MAX_PATH - 24); char* s = strrchr(g_log, '\\'); strcpy(s ? s + 1 : g_log, "eatme_screen.log");
        GetModuleFileNameW(h, g_art, MAX_PATH - 32); wchar_t* w = wcsrchr(g_art, L'\\'); wcscpy(w ? w + 1 : g_art, L"..\\scripts\\eatme\\");
        WIN32_FILE_ATTRIBUTE_DATA a; if (GetFileAttributesExA(g_log, GetFileExInfoStandard, &a) && a.nFileSizeLow > 500000) DeleteFileA(g_log);
        SYSTEMTIME t; GetLocalTime(&t); say("==== EatMe screen %d loaded, %04d-%02d-%02d ====", VERSION, t.wYear, t.wMonth, t.wDay);
        g_wake = CreateEventW(0, FALSE, FALSE, 0);
        CloseHandle(CreateThread(0, 0, worker, 0, 0, 0));
    }
    return TRUE;
}
#endif
