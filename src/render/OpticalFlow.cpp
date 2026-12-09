#include "render/OpticalFlow.h"

#include "common/Log.h"

#include "shaders/FlowSearch_CSMain.h"
#include "shaders/Pyramid_DownCS.h"
#include "shaders/Pyramid_LumaCS.h"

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
