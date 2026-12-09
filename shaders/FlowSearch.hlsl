// Оптический поток, один уровень пирамиды: для каждого блока 8×8 кадра From — куда он
// сдвинулся в кадре To (поиск по сумме модулей разностей яркости, SAD).
//
// Идём от грубого уровня к точному. На самом грубом — полный перебор в радиусе SearchRadius
// (на полном разрешении это ±SearchRadius·2^уровень пикселей). На остальных — кандидаты
// с грубого уровня: вектор «родителя» и восьми его соседей (×2, уровень вдвое больше) и ноль,
// затем уточнение вокруг лучшего. Штраф Lambda за отклонение от предсказания сглаживает поле
// и не даёт ровным участкам (где любой сдвиг одинаково хорош) получать случайные векторы.

Texture2D<float> From : register(t0);
Texture2D<float> To : register(t1);
Texture2D<float4> Coarse : register(t2);  // поток грубого уровня: xy — вектор (пиксели того уровня)
RWTexture2D<float4> Flow : register(u0);   // поток этого уровня: xy — вектор в пикселях, z — средняя ошибка

cbuffer Params : register(b0) {
    int2 LevelSize;       // размер уровня в пикселях
    int2 GridSize;        // блоков на уровне
    int2 CoarseGridSize;  // блоков на грубом уровне
    int SearchRadius;     // радиус перебора вокруг лучшего кандидата
    int HasCoarse;        // 0 — самый грубый уровень
    float Lambda;         // штраф за пиксель отклонения от предсказанного вектора
    float3 Pad;
};

#define BS 8

static float g_ref[BS * BS];  // блок кадра From — читаем один раз

float BlockSad(int2 origin, int2 v) {
    const int2 m = LevelSize - 1;
    float sum = 0;
    [unroll] for (int y = 0; y < BS; ++y)
        [unroll] for (int x = 0; x < BS; ++x)
            sum += abs(g_ref[y * BS + x] - To.Load(int3(clamp(origin + int2(x, y) + v, int2(0, 0), m), 0)));
    return sum * (1.0 / (BS * BS));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(GridSize))) return;
    const int2 origin = int2(id.xy) * BS;
    const int2 m = LevelSize - 1;
    [unroll] for (int y = 0; y < BS; ++y)
        [unroll] for (int x = 0; x < BS; ++x)
            g_ref[y * BS + x] = From.Load(int3(clamp(origin + int2(x, y), int2(0, 0), m), 0));

    float2 pred = 0;
    int2 best = 0;
    float bestCost = 1e9, bestSad = 1;
    if (HasCoarse) {
        const int2 parent = int2(id.xy >> 1);
        const int2 cm = CoarseGridSize - 1;
        pred = Coarse.Load(int3(clamp(parent, int2(0, 0), cm), 0)).xy * 2;
        // Кандидаты: родитель (он же предсказание) — первым, чтобы при равенстве победил он
        [loop] for (int i = 0; i < 10; ++i) {
            int2 v = 0;
            if (i < 9) {
                const uint k = uint(i) - 1;  // соседи 3×3 по порядку
                const int2 d = i == 0 ? int2(0, 0) : int2(int(k % 3) - 1, int(k / 3) - 1);
                v = int2(round(Coarse.Load(int3(clamp(parent + d, int2(0, 0), cm), 0)).xy * 2));
            }
            const float sad = BlockSad(origin, v);
            const float cost = sad + Lambda * length(float2(v) - pred);
            if (cost < bestCost) {
                bestCost = cost;
                bestSad = sad;
                best = v;
            }
        }
    }

    // Уточнение вокруг лучшего (на самом грубом уровне — полный перебор вокруг нуля)
    const int2 center = best;
    [loop] for (int dy = -SearchRadius; dy <= SearchRadius; ++dy)
        [loop] for (int dx = -SearchRadius; dx <= SearchRadius; ++dx) {
            const int2 v = center + int2(dx, dy);
            const float sad = BlockSad(origin, v);
            const float cost = sad + Lambda * length(float2(v) - pred);
            if (cost < bestCost) {
                bestCost = cost;
                bestSad = sad;
                best = v;
            }
        }

    Flow[id.xy] = float4(float2(best), bestSad, 0);
}
