// Захват через DXGI Desktop Duplication (DDA).
//
// Дублирует весь монитор, из кадра вырезаем область игры. Наш оверлей скрыт от захвата
// через SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE), иначе получился бы «зеркальный коридор».
// Плюсы на Windows 10: нет жёлтой рамки. Минус: видит всё, что поверх игры (уведомления и т.п.).
#pragma once

#include "capture/ICapture.h"
#include "common/Common.h"

#include <d3d11.h>
#include <dxgi1_2.h>

#include <atomic>
#include <thread>
#include <vector>

class DdaCapture final : public ICapture {
public:
    ~DdaCapture() override { Stop(); }

    bool Start(GpuDevice& gpu, const TargetInfo& target, FrameRing& ring, DuplicateFilter& dedup) override;
    void Stop() override;
    const char* Name() const override { return "DDA"; }
    uint64_t SkippedUpdates() const override { return skipped_.load(); }

private:
    bool CreateDuplication();
    void ThreadMain();
    bool ChangesTouchGameArea(const DXGI_OUTDUPL_FRAME_INFO& info);

    GpuDevice* gpu_ = nullptr;
    FrameRing* ring_ = nullptr;
    DuplicateFilter* dedup_ = nullptr;
    RECT gameRect_{};  // область игры в координатах кадра рабочего стола
    D3D11_BOX box_{};  // то же самое для CopySubresourceRegion
    ComPtr<IDXGIOutputDuplication> dup_;
    std::vector<uint8_t> metaBuffer_;
    bool lastCreateFailed_ = false;

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> skipped_{0};
};
