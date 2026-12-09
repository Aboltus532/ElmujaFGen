#include "render/Interpolator.h"

#include "common/Log.h"

#include "shaders/Blend_PSMain.h"
#include "shaders/Blend_VSMain.h"

namespace {
struct Params {
    float t;
    float pad[3];
};
}  // namespace

bool Interpolator::Init(ID3D11Device* device) {
    HRESULT hr = device->CreateVertexShader(g_Blend_VSMain, sizeof(g_Blend_VSMain), nullptr, &vs_);
    if (SUCCEEDED(hr)) hr = device->CreatePixelShader(g_Blend_PSMain, sizeof(g_Blend_PSMain), nullptr, &ps_);

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Params);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (SUCCEEDED(hr)) hr = device->CreateBuffer(&cb, nullptr, &params_);

    // Без отсечения граней: полноэкранному треугольнику не важен порядок обхода вершин
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) hr = device->CreateRasterizerState(&rd, &raster_);

    if (FAILED(hr)) Log::Error("Interpolator: failed to create shaders: {}", HrToString(hr));
    return SUCCEEDED(hr);
}

void Interpolator::Blend(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
                         float t, ID3D11RenderTargetView* rtv, UINT width, UINT height) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(params_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        static_cast<Params*>(m.pData)->t = t;
        ctx->Unmap(params_.Get(), 0);
    }

    const D3D11_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
    ID3D11ShaderResourceView* srvs[2] = {a, b};
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->PSSetShaderResources(0, 2, srvs);
    ctx->PSSetConstantBuffers(0, 1, params_.GetAddressOf());
    ctx->RSSetState(raster_.Get());
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->Draw(3, 0);

    // Отвязываем кадры: их текстуры общие с устройством захвата
    ID3D11ShaderResourceView* nullSrv[2] = {};
    ctx->PSSetShaderResources(0, 2, nullSrv);
}
