// Яркостная пирамида кадра для оптического потока.
//
// LumaCS: кадр BGRA → яркость (уровень 0, полное разрешение).
// DownCS: уровень k → уровень k+1 (вдвое меньше, среднее 2×2).
// Поток ищется по яркости: так в 4 раза меньше данных, а движение видно не хуже, чем по цвету.

Texture2D<float4> Frame : register(t0);
Texture2D<float> Src : register(t0);
RWTexture2D<float> Dst : register(u0);

[numthreads(16, 16, 1)]
void LumaCS(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Dst.GetDimensions(w, h);
    if (any(id.xy >= uint2(w, h))) return;
    const float3 c = Frame.Load(int3(id.xy, 0)).rgb;
    Dst[id.xy] = dot(c, float3(0.299, 0.587, 0.114));
}

[numthreads(16, 16, 1)]
void DownCS(uint3 id : SV_DispatchThreadID) {
    uint w, h, sw, sh;
    Dst.GetDimensions(w, h);
    Src.GetDimensions(sw, sh);
    if (any(id.xy >= uint2(w, h))) return;
    const int2 s = int2(id.xy) * 2;
    const int2 m = int2(sw, sh) - 1;  // нечётный размер: последний столбец/строку повторяем
    Dst[id.xy] = 0.25 * (Src.Load(int3(min(s, m), 0)) + Src.Load(int3(min(s + int2(1, 0), m), 0)) +
                         Src.Load(int3(min(s + int2(0, 1), m), 0)) + Src.Load(int3(min(s + int2(1, 1), m), 0)));
}
