// Смешивание двух кадров игры: результат = lerp(A, B, T).
//
// Этап 2 — простейший промежуточный кадр, чтобы проверить всю цепочку
// «захват → генерация → вывод» и пейсинг. Движущиеся объекты при этом двоятся —
// это ожидаемо. На этапе 3 смешивание заменит сдвиг пикселей по оптическому потоку.

Texture2D<float4> FrameA : register(t0);  // предыдущий кадр игры
Texture2D<float4> FrameB : register(t1);  // новый кадр игры

cbuffer Params : register(b0) {
    float T;  // 0 — чистый кадр A, 1 — чистый кадр B
    float3 Pad;
};

// Полноэкранный треугольник без вершинного буфера: координаты из номера вершины (0, 1, 2)
float4 VSMain(uint id : SV_VertexID) : SV_Position {
    const float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    const int3 p = int3(pos.xy, 0);  // пиксель в пиксель: размеры кадра и окна совпадают
    return lerp(FrameA.Load(p), FrameB.Load(p), T);
}
