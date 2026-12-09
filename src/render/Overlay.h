// Окно-оверлей поверх игры и его flip-model swap chain.
//
// Окно никогда не получает фокус (WS_EX_NOACTIVATE), поэтому клавиатура и мышь
// остаются у игры. С clickThrough окно ещё и «прозрачно» для кликов (WS_EX_LAYERED + WS_EX_TRANSPARENT).
// Создаётся и живёт в рендер-потоке: там же обрабатываются его сообщения.
#pragma once

#include "common/Common.h"

#include <d3d11.h>
#include <dxgi1_3.h>

struct GpuDevice;

struct OverlayOptions {
    RECT screenRect{};               // где разместить окно (= область игры на экране)
    bool clickThrough = true;        // мышь проходит сквозь окно в игру
    bool excludeFromCapture = true;  // скрыть окно от захвата экрана (обязательно для DDA)
};

class Overlay {
public:
    Overlay() = default;
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    ~Overlay() { Destroy(); }

    bool Create(GpuDevice& gpu, const OverlayOptions& opt);
    void Destroy();

    void PumpMessages();           // обработать сообщения окна (вызывать в рендер-потоке)
    void SetVisible(bool visible);
    void KeepOnTop();              // на случай, если игра сама встала поверх
    HRESULT Present(UINT syncInterval, UINT flags);

    HANDLE FrameLatencyWaitable() const { return waitable_; }
    IDXGISwapChain2* SwapChain() const { return swapChain_.Get(); }
    ID3D11Texture2D* BackBuffer() const { return backBuffer_.Get(); }
    ID3D11RenderTargetView* BackBufferRtv() const { return rtv_.Get(); }
    UINT Width() const { return width_; }
    UINT Height() const { return height_; }
    bool ClickThroughActive() const { return clickThrough_; }
    bool ExcludedFromCapture() const { return excluded_; }

private:
    bool CreateWindowAndSwapChain(GpuDevice& gpu, const OverlayOptions& opt, bool layered);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    ComPtr<IDXGISwapChain2> swapChain_;
    ComPtr<ID3D11Texture2D> backBuffer_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    HANDLE waitable_ = nullptr;
    UINT width_ = 0, height_ = 0;
    bool visible_ = false;
    bool clickThrough_ = false;
    bool excluded_ = false;
};
