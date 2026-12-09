#include "render/GpuProfiler.h"

#include "common/Log.h"

bool GpuProfiler::Init(ID3D11Device* device, ID3D11DeviceContext* context) {
    context_ = context;
    D3D11_QUERY_DESC dj{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC ts{D3D11_QUERY_TIMESTAMP, 0};
    for (Frame& f : frames_) {
        HRESULT hr = device->CreateQuery(&dj, &f.disjoint);
        if (SUCCEEDED(hr)) hr = device->CreateQuery(&ts, &f.start);
        for (int i = 0; i < kMaxStamps && SUCCEEDED(hr); ++i) hr = device->CreateQuery(&ts, &f.stamps[i]);
        if (FAILED(hr)) {
            Log::Warn("GPU profiler unavailable: {}", HrToString(hr));
            context_ = nullptr;
            return false;
        }
    }
    return true;
}

void GpuProfiler::Begin(uint64_t tag) {
    active_ = nullptr;
    if (!context_) return;
    Frame& f = frames_[write_];
    if (f.pending) return;  // GPU отстал на kFrames кадров — этот кадр не замеряем
    f.tag = tag;
    f.used = 0;
    context_->Begin(f.disjoint.Get());
    context_->End(f.start.Get());
    active_ = &f;
}

void GpuProfiler::Stamp(int index) {
    if (!active_ || index != active_->used || index >= kMaxStamps) return;
    context_->End(active_->stamps[index].Get());
    active_->used = index + 1;
}

void GpuProfiler::End() {
    if (!active_) return;
    context_->End(active_->disjoint.Get());
    active_->pending = true;
    active_ = nullptr;
    write_ = (write_ + 1) % kFrames;
}

bool GpuProfiler::Poll(Result* out) {
    if (!context_) return false;
    Frame& f = frames_[read_];
    if (!f.pending) return false;

    // DONOTFLUSH: не заставляем драйвер отправлять работу раньше времени, просто спрашиваем
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    if (context_->GetData(f.disjoint.Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return false;
    uint64_t start = 0, stamps[kMaxStamps] = {};
    bool ready = context_->GetData(f.start.Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
    for (int i = 0; i < f.used && ready; ++i)
        ready = context_->GetData(f.stamps[i].Get(), &stamps[i], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH) ==
                S_OK;
    if (!ready) return false;

    f.pending = false;
    read_ = (read_ + 1) % kFrames;
    if (dj.Disjoint || dj.Frequency == 0) return Poll(out);  // частота GPU менялась — замер недостоверен

    out->tag = f.tag;
    out->stamps = f.used;
    uint64_t prev = start;
    for (int i = 0; i < f.used; ++i) {
        out->ms[i] = float(double(stamps[i] - prev) * 1000.0 / double(dj.Frequency));
        prev = stamps[i];
    }
    out->totalMs = float(double(prev - start) * 1000.0 / double(dj.Frequency));
    return true;
}
