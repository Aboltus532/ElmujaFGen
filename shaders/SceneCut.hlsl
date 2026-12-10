// Смена сцены: склейка, загрузка, открытое меню — кадры A и B показывают разное.
//
// Признак — для большой доли блоков не нашлось хорошего совпадения ни в одну сторону
// (ошибка и потока A→B, и потока B→A велика) И средняя ошибка блоков высокая. На стенде --flow-test:
// обычные пары — плохих блоков 0–0.1 %, средняя ошибка ~0.000; смена сцены — ~50 % и ~0.12. Интерполировать между такими кадрами бессмысленно:
// промежуточный кадр получится мешаниной. Тогда Interpolate.hlsl просто повторяет кадр A.
// Решение принимается на видеокарте (без чтения на процессор) — задержка не растёт.
//
// Состояние в буфере State (байтовые смещения):
//   0 — плохих блоков в текущей паре (CountCS считает, DecideCS обнуляет)
//   4 — флаг «смена сцены» для текущей пары (его читает интерполяция)
//   8 — сколько смен сцены с начала сессии (для статистики)
//  12 — плохих блоков в последней паре (для стенда качества)
//  16 — сумма ошибок блоков в текущей паре (×1024, CountCS копит, DecideCS обнуляет)
//  20 — средняя ошибка блока в последней паре (×1024, для стенда)

Texture2D<float4> FlowAB : register(t0);  // z — средняя ошибка блока (0…1)
Texture2D<float4> FlowBA : register(t1);
RWByteAddressBuffer State : register(u0);

cbuffer Params : register(b0) {
    uint2 GridSize;     // блоков 8×8
    float BadError;      // ошибка блока, выше которой совпадение считается плохим
    float CutFraction;   // доля плохих блоков, начиная с которой это смена сцены…
    float CutMeanError;  // …если и средняя ошибка блоков выше этой
    float3 Pad;
};

groupshared uint g_bad, g_err;

[numthreads(16, 16, 1)]
void CountCS(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi == 0) {
        g_bad = 0;
        g_err = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    if (all(id.xy < GridSize)) {
        // Блок «плохой», только если не нашёлся ни в одну сторону: у перекрытий хотя бы одна сторона хорошая
        const float e = min(FlowAB.Load(int3(id.xy, 0)).z, FlowBA.Load(int3(id.xy, 0)).z);
        if (e > BadError) InterlockedAdd(g_bad, 1);
        InterlockedAdd(g_err, uint(e * 1024.0));
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0) {
        if (g_bad > 0) State.InterlockedAdd(0, g_bad);
        State.InterlockedAdd(16, g_err);
    }
}

[numthreads(1, 1, 1)]
void DecideCS() {
    const uint bad = State.Load(0);
    const uint blocks = max(GridSize.x * GridSize.y, 1u);
    const float meanError = float(State.Load(16)) / 1024.0 / float(blocks);
    const uint cut = (float(bad) > CutFraction * float(blocks) && meanError > CutMeanError) ? 1 : 0;
    State.Store(4, cut);
    State.Store(8, State.Load(8) + cut);
    State.Store(12, bad);
    State.Store(20, State.Load(16) / blocks);
    State.Store(0, 0);  // для следующей пары
    State.Store(16, 0);
}
