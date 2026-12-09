// Замер времени работы GPU по стадиям (D3D11 timestamp queries) — встроенный бенчмарк.
//
// На каждый выведенный кадр: Begin → Stamp(0) после первой стадии → Stamp(1) после второй … → End.
// Результаты приходят на несколько кадров позже (GPU работает асинхронно) — их забирает Poll,
// не блокируя поток. Если GPU отстал больше, чем на kFrames кадров, кадр просто не замеряется.
#pragma once

#include "common/Common.h"

#include <d3d11.h>

#include <cstdint>

class GpuProfiler {
public:
    static constexpr int kMaxStamps = 4;  // стадий на кадр
    static constexpr int kFrames = 8;     // сколько кадров «в полёте»

    struct Result {
        uint64_t tag = 0;   // что передали в Begin (номер Present)
        int stamps = 0;     // сколько стадий отмечено
        float ms[kMaxStamps] = {};  // длительность каждой стадии
        float totalMs = 0;
    };

    bool Init(ID3D11Device* device, ID3D11DeviceContext* context);
    void Begin(uint64_t tag);
    void Stamp(int index);  // конец стадии index (0, 1, …) — по порядку
    void End();
    bool Poll(Result* out);  // true — выдан готовый результат (вызывать, пока возвращает true)

private:
    struct Frame {
        ComPtr<ID3D11Query> disjoint, start, stamps[kMaxStamps];
        uint64_t tag = 0;
        int used = 0;
        bool pending = false;
    };
    ID3D11DeviceContext* context_ = nullptr;
    Frame frames_[kFrames];
    int write_ = 0, read_ = 0;
    Frame* active_ = nullptr;
};
