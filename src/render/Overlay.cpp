#include "render/Overlay.h"

#include "common/Log.h"
#include "render/GpuDevice.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011  // Windows 10 2004+
#endif

namespace {
constexpr wchar_t kOverlayClass[] = L"ElmujaFGenOverlay";

void RegisterOverlayClass() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;  // настоящий обработчик подставим при создании окна
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kOverlayClass;
    RegisterClassExW(&wc);
    registered = true;
}
}  // namespace

LRESULT CALLBACK Overlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;  // клик по оверлею не забирает фокус у игры
        case WM_NCHITTEST:
            return HTTRANSPARENT;  // для окон нашего же потока — «меня тут нет»
        case WM_ERASEBKGND:
            return 1;  // фон рисует swap chain, GDI не нужен
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool Overlay::Create(GpuDevice& gpu, const OverlayOptions& opt) {
    if (CreateWindowAndSwapChain(gpu, opt, opt.clickThrough)) return true;
    if (opt.clickThrough) {
        // Запасной путь: обычное (не layered) окно. Фокус оно всё равно не забирает,
        // но клики мышью будут приходить в него, а не в игру.
        Log::Warn("Overlay: click-through window failed, creating a regular one");
        Destroy();
        return CreateWindowAndSwapChain(gpu, opt, false);
    }
    return false;
}

bool Overlay::CreateWindowAndSwapChain(GpuDevice& gpu, const OverlayOptions& opt, bool layered) {
    RegisterOverlayClass();
    const RECT& r = opt.screenRect;
    width_ = UINT(r.right - r.left);
    height_ = UINT(r.bottom - r.top);

    // WS_EX_TOOLWINDOW — не показывать в Alt+Tab и на панели задач
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if (layered) exStyle |= WS_EX_LAYERED | WS_EX_TRANSPARENT;

    hwnd_ = CreateWindowExW(exStyle, kOverlayClass, L"ElmujaFGen Overlay", WS_POPUP, r.left, r.top, int(width_),
                            int(height_), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) {
        Log::Error("Overlay: CreateWindowEx: error {}", GetLastError());
        return false;
    }
    SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Overlay::WndProc));

    if (layered && !SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA)) {
        Log::Error("Overlay: SetLayeredWindowAttributes: error {}", GetLastError());
        return false;
    }
    clickThrough_ = layered;

    if (opt.excludeFromCapture) {
        excluded_ = SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE) != FALSE;
        if (!excluded_) {
            Log::Error("Overlay: SetWindowDisplayAffinity(EXCLUDEFROMCAPTURE): error {}", GetLastError());
            return false;
        }
    }

    // Flip-model swap chain: меньше задержка и копирований, чем у старого BitBlt-режима
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width_;
    desc.Height = height_;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;  // тот же формат, что у захвата — можно копировать 1:1
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (gpu.tearingSupported) desc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = gpu.factory->CreateSwapChainForHwnd(gpu.device.Get(), hwnd_, &desc, nullptr, nullptr, &sc1);
    if (FAILED(hr)) {
        Log::Error("Overlay: CreateSwapChainForHwnd ({}): {}", layered ? "layered" : "regular window",
                   HrToString(hr));
        return false;
    }
    gpu.factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    sc1.As(&swapChain_);

    // Два кадра в очереди, а не один. Захват приносит не больше кадра на vblank, поэтому очередь
    // не растёт и задержку это не добавляет. А с одним местом, когда кадры игры идут на каждом
    // vblank, swap chain освобождался почти одновременно с приходом нового кадра (запас < 1 мс);
    // проиграв эту гонку, цикл «залипал»: каждый кадр ждал целый период (замер: 25.8 мс вместо 12.4).
    swapChain_->SetMaximumFrameLatency(2);
    waitable_ = swapChain_->GetFrameLatencyWaitableObject();

    // В D3D11 буфер 0 всегда означает «текущий back buffer» — RTV создаём один раз
    swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer_));
    hr = gpu.device->CreateRenderTargetView(backBuffer_.Get(), nullptr, &rtv_);
    if (FAILED(hr)) {
        Log::Error("Overlay: CreateRenderTargetView: {}", HrToString(hr));
        return false;
    }

    Log::Info("Overlay: {}x{} at ({}, {}), click-through: {}, excluded from capture: {}", width_, height_, r.left, r.top,
              clickThrough_, excluded_);
    return true;
}

void Overlay::Destroy() {
    rtv_.Reset();
    backBuffer_.Reset();
    swapChain_.Reset();
    if (waitable_) CloseHandle(waitable_);
    waitable_ = nullptr;
    if (hwnd_) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    visible_ = false;
    clickThrough_ = false;
    excluded_ = false;
}

void Overlay::PumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void Overlay::SetVisible(bool visible) {
    if (!hwnd_ || visible == visible_) return;
    visible_ = visible;
    if (visible)
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    else
        ShowWindow(hwnd_, SW_HIDE);
}

void Overlay::KeepOnTop() {
    if (hwnd_ && visible_)
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

HRESULT Overlay::Present(UINT syncInterval, UINT flags) {
    return swapChain_->Present(syncInterval, flags);
}
