// Маска HUD — по истории неподвижных пикселей.
//
// HUD (прицел, мини-карта, текст) не меняется много кадров подряд, а фон под ним движется.
// По одной паре кадров HUD не отличить от однотонного фона, по которому пролетел объект: в обоих
// случаях пиксель в A и B одинаковый. Отличает их история: для каждого пикселя считаем, сколько
// пар кадров подряд он не менялся. Если долго — это HUD, и интерполяция выводит его на месте
// (Interpolate.hlsl), а не сдвигает вместе с фоном.
// Вызывается один раз на каждый новый кадр игры: A — предыдущий, B — новый.

Texture2D<float4> FrameA : register(t0);
Texture2D<float4> FrameB : register(t1);
RWTexture2D<uint> Count : register(u0);  // сколько пар кадров подряд пиксель не менялся (до 255)

static const float kSameTolerance = 1.5 / 255.0;  // полтора шага 8-битного цвета

[numthreads(16, 16, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Count.GetDimensions(w, h);
    if (any(id.xy >= uint2(w, h))) return;
    const float3 a = FrameA.Load(int3(id.xy, 0)).rgb, b = FrameB.Load(int3(id.xy, 0)).rgb;
    Count[id.xy] = all(abs(a - b) <= kSameTolerance) ? min(Count[id.xy] + 1, 255u) : 0;
}
