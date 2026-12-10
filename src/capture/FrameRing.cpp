#include "capture/FrameRing.h"

#include "common/Log.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>

namespace {
constexpr UINT64 kKey = 0;           // оба устройства используют один ключ — обычный мьютекс
constexpr DWORD kSyncTimeoutMs = 100;
}  // namespace

bool FrameRing::Init(ID3D11Device* renderDevice, ID3D11Device* captureDevice, UINT width, UINT height,
                     DXGI_FORMAT format) {
    Reset();

    ComPtr<ID3D11Device1> capture1;
    if (FAILED(captureDevice->QueryInterface(IID_PPV_ARGS(&capture1)))) {
        Log::Error("FrameRing: ID3D11Device1 not available (D3D11.1 required)");
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    // SRV — для шейдеров интерполяции (этап 2+), RTV — для отладочных видов
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    for (Slot& s : slots_) {
        HRESULT hr = renderDevice->CreateTexture2D(&desc, nullptr, &s.tex);
        if (SUCCEEDED(hr)) hr = s.tex.As(&s.renderMutex);
        if (SUCCEEDED(hr)) hr = renderDevice->CreateShaderResourceView(s.tex.Get(), nullptr, &s.srv);

        // Открываем ту же текстуру на устройстве захвата
        HANDLE shared = nullptr;
        ComPtr<IDXGIResource1> resource;
        if (SUCCEEDED(hr)) hr = s.tex.As(&resource);
        if (SUCCEEDED(hr))
            hr = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr,
                                              &shared);
        if (SUCCEEDED(hr)) hr = capture1->OpenSharedResource1(shared, IID_PPV_ARGS(&s.captureTex));
        if (shared) CloseHandle(shared);
        if (SUCCEEDED(hr)) hr = s.captureTex.As(&s.captureMutex);

        if (FAILED(hr)) {
            Log::Error("FrameRing: shared texture {}x{}: {}", width, height, HrToString(hr));
            Reset();
            return false;
        }
    }
    newFrameEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // автосброс
    width_ = width;
    height_ = height;
    Log::Info("FrameRing: {} slots of {}x{} ({:.1f} MB VRAM)", kSlots, width, height,
              kSlots * double(width) * height * 4 / (1024.0 * 1024.0));
    return true;
}

void FrameRing::Reset() {
    std::lock_guard lock(mutex_);
    for (Slot& s : slots_) s = Slot{};
    latest_ = -1;
    nextId_ = 1;
    if (newFrameEvent_) CloseHandle(newFrameEvent_);
    newFrameEvent_ = nullptr;
    width_ = height_ = 0;
}

int FrameRing::BeginWrite() {
    int best = -1;
    {
        std::lock_guard lock(mutex_);
        // Самый старый слот, который никто не читает и который не является последним кадром
        for (int i = 0; i < kSlots; ++i) {
            const Slot& s = slots_[i];
            if (s.writing || s.readers > 0 || i == latest_) continue;
            if (best < 0 || s.meta.frameId < slots_[best].meta.frameId) best = i;
        }
        if (best < 0) return -1;
        slots_[best].writing = true;
        slots_[best].meta = {};  // старый кадр этого слота сейчас будет затёрт
    }
    // Слот наш; mutex берём вне общей блокировки, чтобы не тормозить рендер-поток
    if (slots_[best].captureMutex->AcquireSync(kKey, kSyncTimeoutMs) != S_OK) {
        std::lock_guard lock(mutex_);
        slots_[best].writing = false;
        return -1;
    }
    return best;
}

void FrameRing::EndWrite(int slot, FrameMeta meta, bool publish) {
    slots_[slot].captureMutex->ReleaseSync(kKey);
    {
        std::lock_guard lock(mutex_);
        Slot& s = slots_[slot];
        s.writing = false;
        if (!publish) return;  // повтор: слот свободен, «последний кадр» прежний
        meta.frameId = nextId_++;
        s.meta = meta;
        latest_ = slot;
    }
    SetEvent(newFrameEvent_);
}

int FrameRing::AcquireNext(uint64_t afterId, FrameMeta* meta) {
    std::lock_guard lock(mutex_);
    int best = -1;
    for (int i = 0; i < kSlots; ++i) {
        const Slot& s = slots_[i];
        if (s.writing || s.meta.frameId <= afterId) continue;
        if (best < 0 || s.meta.frameId < slots_[best].meta.frameId) best = i;
    }
    if (best < 0) return -1;
    slots_[best].readers++;
    if (meta) *meta = slots_[best].meta;
    return best;
}

int FrameRing::AcquireLatest(FrameMeta* meta) {
    std::lock_guard lock(mutex_);
    if (latest_ < 0) return -1;
    slots_[latest_].readers++;
    if (meta) *meta = slots_[latest_].meta;
    return latest_;
}

void FrameRing::Release(int slot) {
    std::lock_guard lock(mutex_);
    if (slot >= 0 && slot < kSlots && slots_[slot].readers > 0) slots_[slot].readers--;
}

bool FrameRing::BeginRead(int slot) {
    return slots_[slot].renderMutex->AcquireSync(kKey, kSyncTimeoutMs) == S_OK;
}

void FrameRing::EndRead(int slot) {
    slots_[slot].renderMutex->ReleaseSync(kKey);
}

uint64_t FrameRing::PublishedCount() const {
    std::lock_guard lock(mutex_);
    return nextId_ - 1;
}
