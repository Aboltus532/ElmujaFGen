// Построение промежуточного кадра между двумя кадрами игры.
//
// Этап 2: простое смешивание lerp(A, B, t) (шейдер Blend.hlsl) — движущиеся объекты двоятся,
// зато проверяется вся цепочка и пейсинг. На этапе 3 здесь появится сдвиг по оптическому потоку.
#pragma once

#include "common/Common.h"

#include <d3d11.h>

class Interpolator {
public:
    bool Init(ID3D11Device* device);

    // Кадр между a (t = 0) и b (t = 1) в rtv размером width × height (размеры кадров такие же)
    void Blend(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, float t,
               ID3D11RenderTargetView* rtv, UINT width, UINT height);

private:
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> params_;
    ComPtr<ID3D11RasterizerState> raster_;
};
