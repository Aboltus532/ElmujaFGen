// Промежуточный кадр по оптическому потоку (вершинный шейдер — полноэкранный треугольник из Blend.hlsl).
//
// Пиксель p кадра в момент T (0 — кадр A, 1 — кадр B) движется с вектором v (A→B):
// в кадре A он был в pA = p − T·v, в кадре B будет в pB = p + (1−T)·v.
// Какой v у пикселя p — заранее неизвестно: поток посчитан по блокам кадров A и B, а не кадра T,
// и на границе движущегося объекта и фона вектор «в точке p» часто чужой (от этого фон вокруг
// объекта размазывается). Поэтому пробуем кандидатов — векторы соседних блоков обоих потоков —
// и берём тот, при котором точки pA и pB лучше всего совпадают по яркости (небольшое окно «крестом»).
// Так делают интерполяторы в телевизорах (двунаправленный поиск в точке промежуточного кадра).

Texture2D<float4> FrameA : register(t0);
Texture2D<float4> FrameB : register(t1);
Texture2D<float4> FlowAB : register(t2);  // поток A→B по блокам 8×8: xy — вектор в пикселях, z — ошибка
Texture2D<float4> FlowBA : register(t3);  // поток B→A
Texture2D<float> LumaA : register(t4);    // яркость A и B (уровень 0 пирамиды) — для сравнения кандидатов
Texture2D<float> LumaB : register(t5);
SamplerState Linear : register(s0);       // билинейный, с прижатием к краю

cbuffer Params : register(b0) {
    float T;
    float ErrBias;          // (не используется в этой версии)
    float2 InvSize;         // 1 / размер кадра
    float2 InvGridPixels;   // 1 / (блоков × 8): пиксель → координата текстуры потока
    float2 GridSize;        // блоков по x и y
};

// Несовпадение A и B для кандидата v: сумма модулей разности яркости в 5 точках «крестом»
float Cost(float2 p, float2 v) {
    const float2 pa = p - T * v, pb = p + (1 - T) * v;
    float c = 0;
    [unroll] for (int i = 0; i < 5; ++i) {
        const float2 d = i == 0 ? float2(0, 0) : (i == 1 ? float2(-1.5, 0) : (i == 2 ? float2(1.5, 0)
                       : (i == 3 ? float2(0, -1.5) : float2(0, 1.5))));
        c += abs(LumaA.SampleLevel(Linear, (pa + d) * InvSize, 0) - LumaB.SampleLevel(Linear, (pb + d) * InvSize, 0));
    }
    return c;
}

// Проверка «видна ли точка в обоих кадрах» по согласованности потоков (для перекрытий у границ
// движущихся объектов) пробовалась и ухудшила результат: поток — по блокам 8×8, и на границе блок
// содержит и объект, и фон, поэтому проверка там ненадёжна (стенд: 22.3 дБ против 24.2).
// Вернёмся к ней, когда поток будет уточняться до отдельных пикселей.
void Try(float2 p, float2 v, inout float2 best, inout float bestCost) {
    const float c = Cost(p, v);
    if (c < bestCost) {
        bestCost = c;
        best = v;
    }
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    const float2 p = pos.xy;  // центр пикселя (x + 0.5, y + 0.5)
    float2 best = 0;
    float bestCost = 1e9;

    // Кандидаты 1–2: сглаженные (билинейно) векторы обоих потоков в точке p — для плавных областей
    Try(p, FlowAB.SampleLevel(Linear, p * InvGridPixels, 0).xy, best, bestCost);
    Try(p, -FlowBA.SampleLevel(Linear, p * InvGridPixels, 0).xy, best, bestCost);

    // Кандидаты 3–10: векторы четырёх ближайших блоков каждого потока — для границ объектов
    const float2 g = p * (1.0 / 8.0) - 0.5;  // координата в сетке блоков (центры блоков — в целых)
    const int2 g0 = int2(floor(g));
    const int2 gm = int2(GridSize) - 1;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 b = clamp(g0 + int2(i & 1, i >> 1), int2(0, 0), gm);
        Try(p, FlowAB.Load(int3(b, 0)).xy, best, bestCost);
        Try(p, -FlowBA.Load(int3(b, 0)).xy, best, bestCost);
    }

    const float4 cA = FrameA.SampleLevel(Linear, (p - T * best) * InvSize, 0);
    const float4 cB = FrameB.SampleLevel(Linear, (p + (1 - T) * best) * InvSize, 0);
    return lerp(cA, cB, T);
}
