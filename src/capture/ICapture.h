// Общий интерфейс захвата. Реализации: DdaCapture (основной на Windows 10) и WgcCapture.
// Захват кладёт кадры в FrameRing — только на GPU, без копирования в оперативную память.
#pragma once

#include "app/TargetWindow.h"

#include <cstdint>

struct GpuDevice;
class FrameRing;
class DuplicateFilter;

class ICapture {
public:
    virtual ~ICapture() = default;

    // Запускает захват области target.captureRect. Кольцо уже создано нужного размера.
    // gpu — отдельное устройство захвата (не то, на котором рисует оверлей).
    // dedup — фильтр повторных кадров на том же устройстве: повторы в кольцо не попадают.
    virtual bool Start(GpuDevice& gpu, const TargetInfo& target, FrameRing& ring, DuplicateFilter& dedup) = 0;
    virtual void Stop() = 0;
    virtual const char* Name() const = 0;

    // Сколько обновлений рабочего стола пришло без изменений в области игры (диагностика)
    virtual uint64_t SkippedUpdates() const { return 0; }
};
