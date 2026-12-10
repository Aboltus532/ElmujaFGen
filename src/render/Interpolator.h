// Построение промежуточного кадра между двумя кадрами игры.
//
// Interpolate — по оптическому потоку (этап 3, shaders/Interpolate.hlsl): каждый пиксель берётся
// из того места кадров A и B, откуда он приехал, с учётом перекрытий.
// Blend — простое смешивание lerp(A, B, t) (этап 2, shaders/Blend.hlsl): запасной вариант,
// движущиеся объекты двоятся.
#pragma once

#include "common/Common.h"

#include <d3d11.h>

class Interpolator {
public:
    bool Init(ID3D11Device* device);

    // Кадр между a (t = 0) и b (t = 1) в rtv размером width × height (размеры кадров такие же)
    void Blend(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, float t,
               ID3D11RenderTargetView* rtv, UINT width, UINT height);

    // То же по оптическому потоку: flowAB — поток A→B, flowBA — B→A (сетка блоков 8×8 gridW × gridH),
    // lumaA / lumaB — яркость кадров (для выбора вектора в каждой точке), cutState — флаг смены сцены
    // (OpticalFlow::CutState): при смене сцены выводится кадр A; hudMask — маска HUD (OpticalFlow::HudMask)
    void Interpolate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b,
                     ID3D11ShaderResourceView* flowAB, ID3D11ShaderResourceView* flowBA,
                     ID3D11ShaderResourceView* lumaA, ID3D11ShaderResourceView* lumaB,
                     ID3D11ShaderResourceView* cutState, ID3D11ShaderResourceView* hudMask, UINT gridW, UINT gridH,
                     float t, ID3D11RenderTargetView* rtv, UINT width, UINT height);

private:
    void DrawFullscreen(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11Buffer* params, UINT srvCount,
                        ID3D11ShaderResourceView* const* srvs, ID3D11RenderTargetView* rtv, UINT width, UINT height);

    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> blendPs_, interpPs_;
    ComPtr<ID3D11Buffer> blendParams_, interpParams_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11SamplerState> linear_;
};
