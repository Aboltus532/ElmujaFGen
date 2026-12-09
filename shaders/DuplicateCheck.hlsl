// Тот же кадр или новый?
//
// Захват иногда присылает кадр, который не отличается от предыдущего: WGC на Windows 10 —
// на каждую композицию рабочего стола, DDA — когда меняется что-то поверх игры.
// Для генерации кадров такие дубли вредны: интервал между «кадрами игры» получается ложным.
//
// Сравниваем новый кадр с «подписью» последнего принятого — каждым Step-м пикселем по x и y —
// и заодно записываем подпись нового кадра. Результат — число отличающихся точек в Diff[0].

Texture2D<float4> Frame : register(t0);     // только что захваченный кадр
Texture2D<float4> PrevSig : register(t1);   // подпись последнего принятого кадра
RWTexture2D<float4> NewSig : register(u0);  // сюда — подпись этого кадра
RWByteAddressBuffer Diff : register(u1);    // [0] — число отличающихся точек

cbuffer Params : register(b0) {
    uint2 SigSize;  // размер подписи (кадр / Step)
    uint Step;
    uint Pad;
};

groupshared uint g_count;  // счётчик группы: одно атомарное сложение в буфер на группу, а не на пиксель

[numthreads(16, 16, 1)]
void CSMain(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi == 0) g_count = 0;
    GroupMemoryBarrierWithGroupSync();

    if (all(id.xy < SigSize)) {
        const float4 c = Frame.Load(int3(id.xy * Step, 0));
        NewSig[id.xy] = c;
        // Кадры копируются без потерь, поэтому сравниваем точно (с допуском в полшага 8 бит)
        if (any(abs(c - PrevSig.Load(int3(id.xy, 0))) > 0.5 / 255.0)) InterlockedAdd(g_count, 1);
    }

    GroupMemoryBarrierWithGroupSync();
    if (gi == 0 && g_count > 0) Diff.InterlockedAdd(0, g_count);
}
