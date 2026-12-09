#include "capture/WgcCapture.h"

#include "capture/DuplicateFilter.h"
#include "capture/FrameRing.h"
#include "common/Log.h"
#include "render/GpuDevice.h"

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

#include <algorithm>

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wdx = winrt::Windows::Graphics::DirectX;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;
using winrt::Windows::Foundation::Metadata::ApiInformation;

bool WgcCapture::Start(GpuDevice& gpu, const TargetInfo& target, FrameRing& ring, DuplicateFilter& dedup) {
    gpu_ = &gpu;
    ring_ = &ring;
    dedup_ = &dedup;
    clientOffset_ = {target.captureRect.left - target.frameBounds.left,
                     target.captureRect.top - target.frameBounds.top};

    try {
        if (!wgc::GraphicsCaptureSession::IsSupported()) {
            Log::Error("WGC is not supported by this version of Windows");
            return false;
        }

        // WinRT-обёртка над нашим D3D11-устройством: кадры будут создаваться прямо на нём
        ComPtr<IDXGIDevice> dxgiDevice;
        gpu.device.As(&dxgiDevice);
        winrt::com_ptr<::IInspectable> inspectable;
        winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), inspectable.put()));
        rtDevice_ = inspectable.as<wd3d::IDirect3DDevice>();

        // Объект захвата для конкретного окна (HWND)
        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        winrt::check_hresult(
            interop->CreateForWindow(target.hwnd, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(item_)));

        // Free-threaded пул: кадры приходят в пуле потоков, без очереди сообщений
        poolSize_ = item_.Size();
        pool_ = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
            rtDevice_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, poolSize_);
        session_ = pool_.CreateCaptureSession(item_);

        // Курсор не захватываем: настоящий системный курсор и так рисуется поверх оверлея
        if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",
                                              L"IsCursorCaptureEnabled"))
            session_.IsCursorCaptureEnabled(false);

        // Жёлтую рамку можно убрать только на Windows 11
        if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession",
                                              L"IsBorderRequired")) {
            try {
                wgc::GraphicsCaptureAccess::RequestAccessAsync(wgc::GraphicsCaptureAccessKind::Borderless).get();
                session_.IsBorderRequired(false);
            } catch (const winrt::hresult_error& e) {
                Log::Warn("WGC: could not remove the yellow capture border: {}", ToUtf8(e.message()));
            }
        } else {
            Log::Info("WGC: this version of Windows cannot hide the yellow capture border");
        }

        {
            std::lock_guard lock(mutex_);
            running_ = true;
        }
        frameToken_ = pool_.FrameArrived({this, &WgcCapture::OnFrameArrived});
        session_.StartCapture();

        Log::Info("WGC: capturing window {}x{}, client area offset ({}, {})", poolSize_.Width,
                  poolSize_.Height, clientOffset_.x, clientOffset_.y);
        return true;
    } catch (const winrt::hresult_error& e) {
        Log::Error("WGC: {} ({})", ToUtf8(e.message()), HrToString(e.code()));
        Stop();
        return false;
    }
}

void WgcCapture::Stop() {
    {
        std::lock_guard lock(mutex_);  // ждём, пока закончится колбэк, если он сейчас идёт
        running_ = false;
    }
    try {
        if (pool_ && frameToken_.value != 0) pool_.FrameArrived(frameToken_);
        frameToken_ = {};
        if (session_) session_.Close();
        if (pool_) pool_.Close();
    } catch (const winrt::hresult_error& e) {
        Log::Warn("WGC: error while stopping: {}", ToUtf8(e.message()));
    }
    session_ = nullptr;
    pool_ = nullptr;
    item_ = nullptr;
    rtDevice_ = nullptr;
}

void WgcCapture::OnFrameArrived(wgc::Direct3D11CaptureFramePool const& sender,
                                winrt::Windows::Foundation::IInspectable const&) {
    std::lock_guard lock(mutex_);
    if (!running_) return;

    const wgc::Direct3D11CaptureFrame frame = sender.TryGetNextFrame();
    if (!frame) return;
    const int64_t arrival = QpcNow();
    const winrt::Windows::Graphics::SizeInt32 size = frame.ContentSize();

    auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    ComPtr<ID3D11Texture2D> texture;
    if (SUCCEEDED(access->GetInterface(IID_PPV_ARGS(&texture)))) {
        // Вырезаем клиентскую область окна (без рамки и заголовка), не выходя за размер кадра
        D3D11_BOX box{};
        box.left = UINT(std::clamp<LONG>(clientOffset_.x, 0, size.Width));
        box.top = UINT(std::clamp<LONG>(clientOffset_.y, 0, size.Height));
        box.right = std::min<UINT>(box.left + ring_->Width(), UINT(size.Width));
        box.bottom = std::min<UINT>(box.top + ring_->Height(), UINT(size.Height));
        box.back = 1;

        if (box.right > box.left && box.bottom > box.top) {
            const int slot = ring_->BeginWrite();
            if (slot >= 0) {
                gpu_->context->CopySubresourceRegion(ring_->CaptureTexture(slot), 0, 0, 0, 0, texture.Get(), 0,
                                                     &box);
                // WGC на Windows 10 присылает кадр на каждую композицию — повторы не публикуем
                const bool duplicate = dedup_->IsDuplicate(ring_->CaptureTexture(slot));
                gpu_->context->Flush();  // отправить копию на GPU до освобождения mutex
                FrameMeta meta;
                meta.captureQpc = Hns100ToQpc(frame.SystemRelativeTime().count());
                meta.arrivalQpc = arrival;
                ring_->EndWrite(slot, meta, !duplicate);
            }
        }
    }
    frame.Close();

    // Окно поменяло размер — пересоздаём пул (саму сессию перезапустит главный поток)
    if (size.Width != poolSize_.Width || size.Height != poolSize_.Height) {
        poolSize_ = size;
        sender.Recreate(rtDevice_, wdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
    }
}
