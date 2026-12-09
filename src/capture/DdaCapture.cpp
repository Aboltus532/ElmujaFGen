#include "capture/DdaCapture.h"

#include "capture/DuplicateFilter.h"
#include "capture/FrameRing.h"
#include "common/Log.h"
#include "render/GpuDevice.h"

#include <dxgi1_5.h>

#include <algorithm>

bool DdaCapture::Start(GpuDevice& gpu, const TargetInfo& target, FrameRing& ring, DuplicateFilter& dedup) {
    gpu_ = &gpu;
    ring_ = &ring;
    dedup_ = &dedup;

    DXGI_OUTPUT_DESC od{};
    gpu.output->GetDesc(&od);
    if (od.Rotation != DXGI_MODE_ROTATION_IDENTITY && od.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED)
        Log::Warn("DDA: the monitor is rotated — only landscape orientation is supported for now");

    // Кадр DDA — это весь монитор; переводим область игры в его координаты
    const RECT& desk = od.DesktopCoordinates;
    gameRect_ = {target.captureRect.left - desk.left, target.captureRect.top - desk.top,
                 target.captureRect.right - desk.left, target.captureRect.bottom - desk.top};
    box_ = {UINT(gameRect_.left), UINT(gameRect_.top), 0, UINT(gameRect_.right), UINT(gameRect_.bottom), 1};

    if (!CreateDuplication()) return false;  // первую ошибку сразу сообщаем пользователю

    stop_ = false;
    thread_ = std::thread(&DdaCapture::ThreadMain, this);
    return true;
}

void DdaCapture::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    dup_.Reset();
}

bool DdaCapture::CreateDuplication() {
    dup_.Reset();
    HRESULT hr = E_NOINTERFACE;

    // DuplicateOutput1 сам приводит картинку к нужному формату (например, если включён HDR)
    ComPtr<IDXGIOutput5> output5;
    if (SUCCEEDED(gpu_->output.As(&output5))) {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
        hr = output5->DuplicateOutput1(gpu_->device.Get(), 0, UINT(std::size(formats)), formats, &dup_);
    }
    if (FAILED(hr)) {
        ComPtr<IDXGIOutput1> output1;
        if (SUCCEEDED(gpu_->output.As(&output1))) hr = output1->DuplicateOutput(gpu_->device.Get(), &dup_);
    }
    if (FAILED(hr)) {
        if (!lastCreateFailed_) Log::Error("DDA: DuplicateOutput: {}", HrToString(hr));
        lastCreateFailed_ = true;
        dup_.Reset();
        return false;
    }

    DXGI_OUTDUPL_DESC dd{};
    dup_->GetDesc(&dd);
    Log::Info("DDA: duplicating monitor {}x{}, game area {}x{} at ({}, {})", dd.ModeDesc.Width,
              dd.ModeDesc.Height, gameRect_.right - gameRect_.left, gameRect_.bottom - gameRect_.top, gameRect_.left,
              gameRect_.top);
    lastCreateFailed_ = false;
    return true;
}

// Изменилось ли что-то внутри области игры?
// DDA присылает кадр при любом обновлении рабочего стола (часы в трее, другие окна),
// а нам нужны только настоящие кадры игры — иначе «FPS игры» будет врать.
bool DdaCapture::ChangesTouchGameArea(const DXGI_OUTDUPL_FRAME_INFO& info) {
    if (info.TotalMetadataBufferSize == 0) return false;  // картинка не менялась
    if (metaBuffer_.size() < info.TotalMetadataBufferSize) metaBuffer_.resize(info.TotalMetadataBufferSize);

    auto touches = [&](const RECT& r) {
        RECT tmp;
        return IntersectRect(&tmp, &r, &gameRect_) != FALSE;
    };

    UINT bytes = 0;
    if (FAILED(dup_->GetFrameMoveRects(UINT(metaBuffer_.size()),
                                       reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(metaBuffer_.data()), &bytes)))
        return true;  // не смогли проверить — считаем кадр новым
    const auto* moves = reinterpret_cast<const DXGI_OUTDUPL_MOVE_RECT*>(metaBuffer_.data());
    for (UINT i = 0; i < bytes / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++i)
        if (touches(moves[i].DestinationRect)) return true;

    if (FAILED(dup_->GetFrameDirtyRects(UINT(metaBuffer_.size()), reinterpret_cast<RECT*>(metaBuffer_.data()),
                                        &bytes)))
        return true;
    const auto* dirty = reinterpret_cast<const RECT*>(metaBuffer_.data());
    for (UINT i = 0; i < bytes / sizeof(RECT); ++i)
        if (touches(dirty[i])) return true;

    return false;
}

void DdaCapture::ThreadMain() {
    SetThreadDescription(GetCurrentThread(), L"ElmujaFGen: DDA capture");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    // Диагностика первых секунд: сколько кадров, таймаутов и как долго ждали
    int reports = 0, frames = 0, timeouts = 0;
    double maxAcquireMs = 0;
    int64_t reportStart = QpcNow();

    while (!stop_) {
        if (reports < 5 && QpcToMs(QpcNow() - reportStart) >= 2000.0) {
            Log::Info("DDA: last 2 s: {} frames, {} timeouts, {} without changes, AcquireNextFrame max {:.1f} ms", frames,
                      timeouts, skipped_.load(), maxAcquireMs);
            ++reports;
            frames = timeouts = 0;
            maxAcquireMs = 0;
            reportStart = QpcNow();
        }

        if (!dup_ && !CreateDuplication()) {
            Sleep(250);  // например, открыт экран UAC — ждём и пробуем снова
            continue;
        }

        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const int64_t acquireStart = QpcNow();
        const HRESULT hr = dup_->AcquireNextFrame(50, &info, &resource);
        maxAcquireMs = std::max(maxAcquireMs, QpcToMs(QpcNow() - acquireStart));
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {  // игра ничего не нарисовала за 50 мс
            ++timeouts;
            continue;
        }
        ++frames;
        if (FAILED(hr)) {
            // ACCESS_LOST: смена разрешения, UAC, переход игры в эксклюзивный режим — пересоздаём
            Log::Warn("DDA: AcquireNextFrame: {} — recreating duplication", HrToString(hr));
            dup_.Reset();
            Sleep(50);
            continue;
        }
        const int64_t arrival = QpcNow();

        // LastPresentTime == 0 — изменился только курсор, картинки нет
        if (info.LastPresentTime.QuadPart != 0) {
            if (ChangesTouchGameArea(info)) {
                ComPtr<ID3D11Texture2D> desktop;
                if (SUCCEEDED(resource.As(&desktop))) {
                    const int slot = ring_->BeginWrite();
                    if (slot >= 0) {
                        // Копия только на GPU: вырезаем область игры в слот кольца
                        gpu_->context->CopySubresourceRegion(ring_->CaptureTexture(slot), 0, 0, 0, 0, desktop.Get(),
                                                             0, &box_);
                        // Повтор предыдущего кадра (что-то поменялось поверх игры) — не публикуем
                        const bool duplicate = dedup_->IsDuplicate(ring_->CaptureTexture(slot));
                        gpu_->context->Flush();  // отправить копию на GPU до освобождения mutex
                        FrameMeta meta;
                        meta.captureQpc = info.LastPresentTime.QuadPart;  // уже в тиках QPC
                        meta.arrivalQpc = arrival;
                        ring_->EndWrite(slot, meta, !duplicate);
                    }
                }
            } else {
                ++skipped_;
            }
        }
        dup_->ReleaseFrame();
    }
}
