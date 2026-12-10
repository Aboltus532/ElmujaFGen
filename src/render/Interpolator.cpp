#include "render/Interpolator.h"

#include "common/Log.h"

#include "shaders/Blend_PSMain.h"
#include "shaders/Blend_VSMain.h"
#include "shaders/Interpolate_PSMain.h"

#include <cstring>

namespace {
struct BlendParams {
    float t;
    float pad[3];
};
struct InterpParams {
    float t;
    float errBias;  // добавка к ошибке блока в весах: см. Interpolate.hlsl
    float invW, invH;
    float invGridPixelsX, invGridPixelsY;
    float gridW, gridH;
};
static_assert(sizeof(InterpParams) % 16 == 0);

// При ошибках блоков около нуля веса кадров — просто по времени; заметная ошибка (блок не нашёлся,
// например его закрыл движущийся объект) быстро уводит вес к другому кадру
constexpr float kErrBias = 0.02f;

HRESULT CreateDynamicCb(ID3D11Device* device, UINT size, ID3D11Buffer** out) {
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = size;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return device->CreateBuffer(&cb, nullptr, out);
}

template <typename T>
void Upload(ID3D11DeviceContext* ctx, ID3D11Buffer* buffer, const T& value) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, &value, sizeof(T));
        ctx->Unmap(buffer, 0);
    }
}
}  // namespace

bool Interpolator::Init(ID3D11Device* device) {
    HRESULT hr = device->CreateVertexShader(g_Blend_VSMain, sizeof(g_Blend_VSMain), nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(g_Blend_PSMain, sizeof(g_Blend_PSMain), nullptr, &blendPs_);
    if (SUCCEEDED(hr))
        hr = device->CreatePixelShader(g_Interpolate_PSMain, sizeof(g_Interpolate_PSMain), nullptr, &interpPs_);
    if (SUCCEEDED(hr)) hr = CreateDynamicCb(device, sizeof(BlendParams), &blendParams_);
    if (SUCCEEDED(hr)) hr = CreateDynamicCb(device, sizeof(InterpParams), &interpParams_);

    // Без отсечения граней: полноэкранному треугольнику не важен порядок обхода вершин
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rd, &raster_);

    // Билинейная выборка с прижатием к краю: сдвинутые за край точки берут крайний пиксель
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&sd, &linear_);

    if (FAILED(hr)) Log::Error("Interpolator: failed to create shaders: {}", HrToString(hr));
    return SUCCEEDED(hr);
}

void Interpolator::DrawFullscreen(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11Buffer* params,
                                  UINT srvCount, ID3D11ShaderResourceView* const* srvs, ID3D11RenderTargetView* rtv,
                                  UINT width, UINT height) {
    const D3D11_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetShaderResources(0, srvCount, srvs);
    ctx->PSSetConstantBuffers(0, 1, &params);
    ctx->PSSetSamplers(0, 1, linear_.GetAddressOf());
    ctx->RSSetState(raster_.Get());
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->Draw(3, 0);

    // Отвязываем входы: кадры — общие текстуры с устройством захвата, поток — UAV в compute-проходах
    ID3D11ShaderResourceView* nullSrv[8] = {};
    ctx->PSSetShaderResources(0, srvCount, nullSrv);
}

void Interpolator::Blend(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
                         float t, ID3D11RenderTargetView* rtv, UINT width, UINT height) {
    Upload(ctx, blendParams_.Get(), BlendParams{t, {}});
    ID3D11ShaderResourceView* srvs[2] = {a, b};
    DrawFullscreen(ctx, blendPs_.Get(), blendParams_.Get(), 2, srvs, rtv, width, height);
}

void Interpolator::Interpolate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
                               ID3D11ShaderResourceView* flowAB, ID3D11ShaderResourceView* flowBA,
                               ID3D11ShaderResourceView* lumaA, ID3D11ShaderResourceView* lumaB,
                               ID3D11ShaderResourceView* cutState, ID3D11ShaderResourceView* hudMask, UINT gridW,
                               UINT gridH, float t, ID3D11RenderTargetView* rtv, UINT width, UINT height) {
    InterpParams p{};
    p.t = t;
    p.errBias = kErrBias;
    p.invW = 1.0f / float(width);
    p.invH = 1.0f / float(height);
    p.invGridPixelsX = 1.0f / float(gridW * 8);
    p.invGridPixelsY = 1.0f / float(gridH * 8);
    p.gridW = float(gridW);
    p.gridH = float(gridH);
    Upload(ctx, interpParams_.Get(), p);
    ID3D11ShaderResourceView* srvs[8] = {a, b, flowAB, flowBA, lumaA, lumaB, cutState, hudMask};
    DrawFullscreen(ctx, interpPs_.Get(), interpParams_.Get(), 8, srvs, rtv, width, height);
}
