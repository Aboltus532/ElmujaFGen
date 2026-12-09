// Захват окна через Windows Graphics Capture (WGC).
//
// Захватывает только окно игры (оверлей в кадр не попадает сам по себе).
// На Windows 10 система рисует вокруг захватываемого окна жёлтую рамку, отключить её нельзя —
// поэтому на Windows 10 основной способ DDA, а WGC — запасной.
#pragma once

#include "capture/ICapture.h"
#include "common/Common.h"

// unknwn.h нужен до заголовков C++/WinRT, чтобы работала совместимость с классическим COM
#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <mutex>

class WgcCapture final : public ICapture {
public:
    ~WgcCapture() override { Stop(); }

    bool Start(GpuDevice& gpu, const TargetInfo& target, FrameRing& ring, DuplicateFilter& dedup) override;
    void Stop() override;
    const char* Name() const override { return "WGC"; }

private:
    void OnFrameArrived(winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool const& sender,
                        winrt::Windows::Foundation::IInspectable const& args);

    GpuDevice* gpu_ = nullptr;
    FrameRing* ring_ = nullptr;
    DuplicateFilter* dedup_ = nullptr;
    POINT clientOffset_{};  // где клиентская область внутри захваченного окна

    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice rtDevice_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem item_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool pool_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession session_{nullptr};
    winrt::event_token frameToken_{};
    winrt::Windows::Graphics::SizeInt32 poolSize_{};

    // Колбэк приходит из пула потоков WinRT — защищаем его от одновременной остановки
    std::mutex mutex_;
    bool running_ = false;
};
