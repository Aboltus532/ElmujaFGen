#include "render/OpticalFlow.h"

#include "common/Log.h"

#include "shaders/FlowSearch_CSMain.h"
#include "shaders/HudMask_CSMain.h"
#include "shaders/Pyramid_DownCS.h"
#include "shaders/Pyramid_LumaCS.h"
#include "shaders/SceneCut_CountCS.h"
#include "shaders/SceneCut_DecideCS.h"

#include <algorithm>

namespace {

constexpr UINT kBlock = 8;
// Самый грубый уровень — не меньше стольких блоков по каждой стороне
constexpr UINT kMinCoarseBlocks = 4;
// Радиус перебора: на самом грубом уровне — полный перебор (±4 пикселя уровня 5 = ±128 полного
// разрешения), на средних — уточнение ±2, на полном разрешении — ±1
constexpr int kCoarseRadius = 4;
constexpr int kMidRadius = 2;
constexpr int kFineRadius = 1;
// Штраф за пиксель отклонения от предсказанного вектора (в единицах средней ошибки яркости 0…1)
constexpr float kLambda = 0.002f;
// Смена сцены: блок «плохой», если средняя ошибка яркости в обе стороны выше kCutBadError;
// смена сцены — если плохих блоков больше kCutFraction и средняя ошибка блоков выше kCutMeanError.
// Стенд --flow-test: обычные пары — 0–0.1 % плохих блоков и ошибка ~0.000, смены сцены — ~50 % и ~0.12.
constexpr float kCutBadError = 0.10f;
constexpr float kCutFraction = 0.35f;
constexpr float kCutMeanError = 0.05f;

struct CutParams {
    UINT gridW, gridH;
    float badError, cutFraction;
    float cutMeanError;
    float pad[3];
};

struct SearchParams {
    int levelW, levelH;
    int gridW, gridH;
    int coarseW, coarseH;
    int searchRadius;
    int hasCoarse;
    float lambda;
    float pad[3];
};
static_assert(sizeof(SearchParams) % 16 == 0);

UINT Groups(UINT n, UINT group) { return (n + group - 1) / group; }

}  // namespace

bool OpticalFlow::Init(ID3D11Device* device, UINT width, UINT height) {
    HRESULT hr = device->CreateComputeShader(g_Pyramid_LumaCS, sizeof(g_Pyramid_LumaCS), nullptr, &lumaCs_);
    if (SUCCEEDED(hr)) hr = device->CreateComputeShader(g_Pyramid_DownCS, sizeof(g_Pyramid_DownCS), nullptr, &downCs_);
    if (SUCCEEDED(hr))
        hr = device->CreateComputeShader(g_FlowSearch_CSMain, sizeof(g_FlowSearch_CSMain), nullptr, &searchCs_);

    // Уровни: делим пополам, пока на следующем уровне останется хотя бы kMinCoarseBlocks блоков
    numLevels_ = 0;
    UINT w = width, h = height;
    while (numLevels_ < kMaxLevels) {
        levels_[numLevels_] = {w, h, Groups(w, kBlock), Groups(h, kBlock)};
        ++numLevels_;
        const UINT nw = (w + 1) / 2, nh = (h + 1) / 2;
        if (Groups(nw, kBlock) < kMinCoarseBlocks || Groups(nh, kBlock) < kMinCoarseBlocks) break;
        w = nw;
        h = nh;
    }

    for (int l = 0; l < numLevels_ && SUCCEEDED(hr); ++l) {
        const Level& lv = levels_[l];
        // Яркость: R8 — для сравнения блоков точности хватает, а читать вчетверо меньше
        D3D11_TEXTURE2D_DESC td{};
        td.Width = lv.w;
        td.Height = lv.h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (int p = 0; p < 2 && SUCCEEDED(hr); ++p) {
            ComPtr<ID3D11Texture2D> tex;
            hr = device->CreateTexture2D(&td, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(tex.Get(), nullptr, &pyrSrv_[p][l]);
            if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(tex.Get(), nullptr, &pyrUav_[p][l]);
        }
        // Поток: вектор (x, y), ошибка; float16 — хватает и для дробных значений после сглаживания
        D3D11_TEXTURE2D_DESC fd = td;
        fd.Width = lv.gw;
        fd.Height = lv.gh;
        fd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        for (int d = 0; d < 2 && SUCCEEDED(hr); ++d) {
            ComPtr<ID3D11Texture2D> tex;
            hr = device->CreateTexture2D(&fd, nullptr, &tex);
            if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(tex.Get(), nullptr, &flowSrv_[d][l]);
            if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(tex.Get(), nullptr, &flowUav_[d][l]);
        }

        const bool coarsest = l == numLevels_ - 1;
        SearchParams sp{};
        sp.levelW = int(lv.w);
        sp.levelH = int(lv.h);
        sp.gridW = int(lv.gw);
        sp.gridH = int(lv.gh);
        sp.coarseW = coarsest ? 1 : int(levels_[l + 1].gw);
        sp.coarseH = coarsest ? 1 : int(levels_[l + 1].gh);
        sp.searchRadius = coarsest ? kCoarseRadius : (l == 0 ? kFineRadius : kMidRadius);
        sp.hasCoarse = coarsest ? 0 : 1;
        sp.lambda = kLambda;
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(sp);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{&sp, 0, 0};
        if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, &data, &params_[l]);
    }

    // Смена сцены: шейдеры, параметры, буфер состояния (UAV для compute, SRV для интерполяции) и копия для CPU
    if (SUCCEEDED(hr)) hr = device->CreateComputeShader(g_SceneCut_CountCS, sizeof(g_SceneCut_CountCS), nullptr, &cutCountCs_);
    if (SUCCEEDED(hr))
        hr = device->CreateComputeShader(g_SceneCut_DecideCS, sizeof(g_SceneCut_DecideCS), nullptr, &cutDecideCs_);
    if (SUCCEEDED(hr)) {
        const CutParams cp{levels_[0].gw, levels_[0].gh, kCutBadError, kCutFraction, kCutMeanError, {}};
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(cp);
        cb.Usage = D3D11_USAGE_IMMUTABLE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{&cp, 0, 0};
        hr = device->CreateBuffer(&cb, &data, &cutParams_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 32;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        const UINT zeros[8] = {};
        const D3D11_SUBRESOURCE_DATA data{zeros, 0, 0};
        hr = device->CreateBuffer(&bd, &data, &state_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = 8;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        hr = device->CreateUnorderedAccessView(state_.Get(), &ud, &stateUav_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.NumElements = 8;
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        hr = device->CreateShaderResourceView(state_.Get(), &sd, &stateSrv_);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC sb{};
        sb.ByteWidth = 32;
        sb.Usage = D3D11_USAGE_STAGING;
        sb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device->CreateBuffer(&sb, nullptr, &stateStaging_);
    }

    // Маска HUD: счётчик на пиксель. R32_UINT — единственный целый формат, который любая видеокарта
    // с D3D11 умеет и читать, и писать из compute-шейдера (8 МБ на 1080p)
    if (SUCCEEDED(hr)) hr = device->CreateComputeShader(g_HudMask_CSMain, sizeof(g_HudMask_CSMain), nullptr, &hudCs_);
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = width;
        td.Height = height;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_UINT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> tex;
        hr = device->CreateTexture2D(&td, nullptr, &tex);
        if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(tex.Get(), nullptr, &hudSrv_);
        if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(tex.Get(), nullptr, &hudUav_);
    }

    if (FAILED(hr)) {
        Log::Error("Optical flow: failed to create resources: {}", HrToString(hr));
        return false;
    }
    Log::Info("Optical flow (compute): {} levels, {}x{} blocks of 8x8 at full resolution", numLevels_,
              levels_[0].gw, levels_[0].gh);
    return true;
}

void OpticalFlow::BuildPyramid(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* frame, int pyramid) {
    ID3D11ShaderResourceView* nullSrv = nullptr;
    ID3D11UnorderedAccessView* nullUav = nullptr;

    ctx->CSSetShader(lumaCs_.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 1, &frame);
    ctx->CSSetUnorderedAccessViews(0, 1, pyrUav_[pyramid][0].GetAddressOf(), nullptr);
    ctx->Dispatch(Groups(levels_[0].w, 16), Groups(levels_[0].h, 16), 1);

    ctx->CSSetShader(downCs_.Get(), nullptr, 0);
    for (int l = 1; l < numLevels_; ++l) {
        // Прошлый уровень только что был UAV — отвязываем, прежде чем читать его как SRV
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ctx->CSSetShaderResources(0, 1, pyrSrv_[pyramid][l - 1].GetAddressOf());
        ctx->CSSetUnorderedAccessViews(0, 1, pyrUav_[pyramid][l].GetAddressOf(), nullptr);
        ctx->Dispatch(Groups(levels_[l].w, 16), Groups(levels_[l].h, 16), 1);
    }
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    ctx->CSSetShaderResources(0, 1, &nullSrv);
}

void OpticalFlow::Compute(ID3D11DeviceContext* ctx, int from, int to, int dir) {
    ID3D11ShaderResourceView* nullSrv[3] = {};
    ID3D11UnorderedAccessView* nullUav = nullptr;

    ctx->CSSetShader(searchCs_.Get(), nullptr, 0);
    for (int l = numLevels_ - 1; l >= 0; --l) {
        ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
        ID3D11ShaderResourceView* srvs[3] = {pyrSrv_[from][l].Get(), pyrSrv_[to][l].Get(),
                                             l + 1 < numLevels_ ? flowSrv_[dir][l + 1].Get() : nullptr};
        ctx->CSSetShaderResources(0, 3, srvs);
        ctx->CSSetUnorderedAccessViews(0, 1, flowUav_[dir][l].GetAddressOf(), nullptr);
        ctx->CSSetConstantBuffers(0, 1, params_[l].GetAddressOf());
        ctx->Dispatch(Groups(levels_[l].gw, 8), Groups(levels_[l].gh, 8), 1);
    }
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    ctx->CSSetShaderResources(0, 3, nullSrv);
}

void OpticalFlow::DetectSceneCut(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* srvs[2] = {flowSrv_[0][0].Get(), flowSrv_[1][0].Get()};
    ID3D11ShaderResourceView* nullSrv[2] = {};
    ID3D11UnorderedAccessView* nullUav = nullptr;
    ctx->CSSetShaderResources(0, 2, srvs);
    ctx->CSSetUnorderedAccessViews(0, 1, stateUav_.GetAddressOf(), nullptr);
    ctx->CSSetConstantBuffers(0, 1, cutParams_.GetAddressOf());
    ctx->CSSetShader(cutCountCs_.Get(), nullptr, 0);
    ctx->Dispatch(Groups(levels_[0].gw, 16), Groups(levels_[0].gh, 16), 1);
    ctx->CSSetShader(cutDecideCs_.Get(), nullptr, 0);
    ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    ctx->CSSetShaderResources(0, 2, nullSrv);
}

uint64_t OpticalFlow::PollSceneCuts(ID3D11DeviceContext* ctx) {
    if (statePending_) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (ctx->Map(stateStaging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) == S_OK) {
            sceneCuts_ = static_cast<const UINT*>(m.pData)[2];
            ctx->Unmap(stateStaging_.Get(), 0);
            statePending_ = false;
        }
    }
    if (!statePending_) {
        ctx->CopyResource(stateStaging_.Get(), state_.Get());
        statePending_ = true;
    }
    return sceneCuts_;
}

bool OpticalFlow::ReadLastCut(ID3D11DeviceContext* ctx, float* badFraction, float* meanError) {
    ctx->CopyResource(stateStaging_.Get(), state_.Get());
    statePending_ = false;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(stateStaging_.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    const UINT* v = static_cast<const UINT*>(m.pData);
    const bool cut = v[1] != 0;
    if (badFraction) *badFraction = float(v[3]) / float(levels_[0].gw * levels_[0].gh);
    if (meanError) *meanError = float(v[5]) / 1024.0f;
    ctx->Unmap(stateStaging_.Get(), 0);
    return cut;
}

void OpticalFlow::UpdateHudMask(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b) {
    ID3D11ShaderResourceView* srvs[2] = {a, b};
    ID3D11ShaderResourceView* nullSrv[2] = {};
    ID3D11UnorderedAccessView* nullUav = nullptr;
    ctx->CSSetShader(hudCs_.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 2, srvs);
    ctx->CSSetUnorderedAccessViews(0, 1, hudUav_.GetAddressOf(), nullptr);
    ctx->Dispatch(Groups(levels_[0].w, 16), Groups(levels_[0].h, 16), 1);
    ctx->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    ctx->CSSetShaderResources(0, 2, nullSrv);
}

void OpticalFlow::ResetHudMask(ID3D11DeviceContext* ctx) {
    const UINT zeros[4] = {};
    ctx->ClearUnorderedAccessViewUint(hudUav_.Get(), zeros);
}
