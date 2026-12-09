#include "capture/DuplicateFilter.h"

#include "common/Log.h"

#include "shaders/DuplicateCheck_CSMain.h"

namespace {
constexpr UINT kStep = 2;              // сравниваем каждый 2-й пиксель по x и y
constexpr double kReadbackTimeoutMs = 50.0;

struct Params {
    UINT sigW, sigH, step, pad;
};
}  // namespace

bool DuplicateFilter::Init(ID3D11Device* device, ID3D11DeviceContext* context, UINT width, UINT height) {
    Reset();
    device_ = device;
    context_ = context;
    sigW_ = (width + kStep - 1) / kStep;
    sigH_ = (height + kStep - 1) / kStep;

    HRESULT hr = device->CreateComputeShader(g_DuplicateCheck_CSMain, sizeof(g_DuplicateCheck_CSMain), nullptr, &cs_);

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Params);
    cb.Usage = D3D11_USAGE_IMMUTABLE;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const Params p{sigW_, sigH_, kStep, 0};
    const D3D11_SUBRESOURCE_DATA cbData{&p, 0, 0};
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, &cbData, &params_);

    // Две подписи по очереди: одна — последнего принятого кадра, в другую пишем новый
    D3D11_TEXTURE2D_DESC td{};
    td.Width = sigW_;
    td.Height = sigH_;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    for (int i = 0; i < 2 && SUCCEEDED(hr); ++i) {
        hr = device->CreateTexture2D(&td, nullptr, &sig_[i]);
        if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(sig_[i].Get(), nullptr, &sigSrv_[i]);
        if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(sig_[i].Get(), nullptr, &sigUav_[i]);
    }

    // Счётчик отличий (raw-буфер на 4 uint) и его копия для чтения на CPU
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&bd, nullptr, &diff_);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = 4;
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(diff_.Get(), &ud, &diffUav_);
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = 16;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&sd, nullptr, &diffStaging_);

    if (FAILED(hr)) {
        Log::Error("Duplicate filter: failed to create resources: {}", HrToString(hr));
        Reset();
        return false;
    }
    return true;
}

void DuplicateFilter::Reset() {
    cs_.Reset();
    params_.Reset();
    for (int i = 0; i < 2; ++i) {
        sig_[i].Reset();
        sigSrv_[i].Reset();
        sigUav_[i].Reset();
    }
    diff_.Reset();
    diffStaging_.Reset();
    diffUav_.Reset();
    for (CachedSrv& c : srvCache_) c = CachedSrv{};
    cur_ = 0;
    hasPrev_ = false;
    device_ = nullptr;
    context_ = nullptr;
}

ID3D11ShaderResourceView* DuplicateFilter::SrvFor(ID3D11Texture2D* frame) {
    for (CachedSrv& c : srvCache_)
        if (c.tex == frame) return c.srv.Get();
    for (CachedSrv& c : srvCache_) {
        if (c.tex) continue;
        if (FAILED(device_->CreateShaderResourceView(frame, nullptr, &c.srv))) return nullptr;
        c.tex = frame;
        return c.srv.Get();
    }
    return nullptr;  // больше 8 разных текстур не бывает (в кольце 4 слота)
}

bool DuplicateFilter::IsDuplicate(ID3D11Texture2D* frame) {
    if (!enabled_ || !cs_) {
        hasPrev_ = false;  // после включения первый кадр не сравниваем с давно устаревшим
        return false;
    }
    ID3D11ShaderResourceView* frameSrv = SrvFor(frame);
    if (!frameSrv) return false;

    const int next = 1 - cur_;
    ID3D11ShaderResourceView* srvs[2] = {frameSrv, sigSrv_[cur_].Get()};
    ID3D11UnorderedAccessView* uavs[2] = {sigUav_[next].Get(), diffUav_.Get()};
    const UINT zeros[4] = {};
    context_->ClearUnorderedAccessViewUint(diffUav_.Get(), zeros);
    context_->CSSetShader(cs_.Get(), nullptr, 0);
    context_->CSSetShaderResources(0, 2, srvs);
    context_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
    context_->CSSetConstantBuffers(0, 1, params_.GetAddressOf());
    context_->Dispatch((sigW_ + 15) / 16, (sigH_ + 15) / 16, 1);
    // Отвязываем, чтобы текстура слота не осталась «прикреплённой» к конвейеру захвата
    ID3D11ShaderResourceView* nullSrv[2] = {};
    ID3D11UnorderedAccessView* nullUav[2] = {};
    context_->CSSetShaderResources(0, 2, nullSrv);
    context_->CSSetUnorderedAccessViews(0, 2, nullUav, nullptr);
    context_->CopyResource(diffStaging_.Get(), diff_.Get());
    context_->Flush();

    // Ждём результат: несколько байт, но только после того, как GPU выполнит копию и сравнение
    UINT diffCount = 1;
    const int64_t start = QpcNow();
    D3D11_MAPPED_SUBRESOURCE m{};
    HRESULT hr;
    while ((hr = context_->Map(diffStaging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) ==
           DXGI_ERROR_WAS_STILL_DRAWING) {
        if (QpcToMs(QpcNow() - start) > kReadbackTimeoutMs) break;
        SwitchToThread();
    }
    if (SUCCEEDED(hr)) {
        diffCount = *static_cast<const UINT*>(m.pData);
        context_->Unmap(diffStaging_.Get(), 0);
    } else if (!warnedTimeout_) {
        Log::Warn("Duplicate filter: no GPU result within {:.0f} ms — treating the frame as new", kReadbackTimeoutMs);
        warnedTimeout_ = true;
    }

    if (hasPrev_ && diffCount == 0) {
        ++duplicates_;
        return true;  // подпись не меняем: последним принятым остаётся прежний кадр
    }
    cur_ = next;
    hasPrev_ = true;
    return false;
}
