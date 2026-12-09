// Фильтр повторных кадров: отличается ли только что захваченный кадр от последнего принятого.
//
// Работает на устройстве захвата, сразу после копии кадра в слот кольца (пока слот под mutex
// захвата). Сравнение — compute-шейдер DuplicateCheck.hlsl по каждому 2-му пикселю,
// результат (число отличий) читаем обратно на CPU: это несколько байт, а не кадр.
//
// Цена — ожидание, пока GPU выполнит копию и сравнение (обычно 1–3 мс), поэтому фильтр
// включаем только там, где дубли вредят: при генерации кадров и на WGC.
#pragma once

#include "common/Common.h"

#include <d3d11.h>

#include <atomic>

class DuplicateFilter {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, UINT width, UINT height);
    void Reset();

    void SetEnabled(bool on) { enabled_ = on; }
    bool Enabled() const { return enabled_; }

    // true — кадр такой же, как последний принятый (его не нужно публиковать).
    // Если кадр новый, он становится «последним принятым».
    bool IsDuplicate(ID3D11Texture2D* frame);

    uint64_t Duplicates() const { return duplicates_; }

private:
    ID3D11ShaderResourceView* SrvFor(ID3D11Texture2D* frame);

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    ComPtr<ID3D11ComputeShader> cs_;
    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11Texture2D> sig_[2];  // подписи: [cur_] — последнего принятого кадра, другая — для нового
    ComPtr<ID3D11ShaderResourceView> sigSrv_[2];
    ComPtr<ID3D11UnorderedAccessView> sigUav_[2];
    ComPtr<ID3D11Buffer> diff_, diffStaging_;
    ComPtr<ID3D11UnorderedAccessView> diffUav_;
    int cur_ = 0;
    bool hasPrev_ = false;
    UINT sigW_ = 0, sigH_ = 0;

    // SRV на слоты кольца (их всего 4) — создаём один раз на текстуру
    struct CachedSrv {
        ID3D11Texture2D* tex = nullptr;
        ComPtr<ID3D11ShaderResourceView> srv;
    };
    CachedSrv srvCache_[8];

    std::atomic<bool> enabled_{false};
    std::atomic<uint64_t> duplicates_{0};
    bool warnedTimeout_ = false;
};
