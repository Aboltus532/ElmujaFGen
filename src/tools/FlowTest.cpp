#include "tools/FlowTest.h"

#include "common/Common.h"
#include "common/Log.h"
#include "render/FrameDump.h"
#include "render/GpuDevice.h"
#include "render/GpuProfiler.h"
#include "render/Interpolator.h"
#include "render/OpticalFlow.h"
#include "tools/TestScene.h"

#include <d3d11_1.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <vector>

namespace {

struct Target {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11ShaderResourceView> srv;
};

bool MakeTarget(ID3D11Device* device, UINT w, UINT h, Target& t) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &t.tex)) &&
           SUCCEEDED(device->CreateRenderTargetView(t.tex.Get(), nullptr, &t.rtv)) &&
           SUCCEEDED(device->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv));
}

// Кадр в оперативную память (для подсчёта PSNR на CPU — стенд, скорость не важна)
std::vector<uint8_t> Read(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, UINT w, UINT h) {
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    std::vector<uint8_t> out(size_t(w) * h * 4);
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return out;
    ctx->CopyResource(staging.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
        for (UINT y = 0; y < h; ++y)
            memcpy(out.data() + size_t(y) * w * 4, static_cast<const uint8_t*>(m.pData) + size_t(y) * m.RowPitch, w * 4);
        ctx->Unmap(staging.Get(), 0);
    }
    return out;
}

// PSNR по RGB, дБ. mask — учитывать только отмеченные пиксели (пустая — весь кадр)
double Psnr(const std::vector<uint8_t>& img, const std::vector<uint8_t>& ref, const std::vector<uint8_t>& mask) {
    double sum = 0;
    size_t n = 0;
    for (size_t p = 0; p < img.size() / 4; ++p) {
        if (!mask.empty() && !mask[p]) continue;
        for (int c = 0; c < 3; ++c) {
            const double d = double(img[p * 4 + c]) - double(ref[p * 4 + c]);
            sum += d * d;
        }
        n += 3;
    }
    if (n == 0 || sum == 0) return 99.0;
    return 10.0 * std::log10(255.0 * 255.0 / (sum / double(n)));
}

}  // namespace

int RunFlowTest(const std::filesystem::path& logDir, int width, int height) {
    const UINT w = UINT(width), h = UINT(height);
    Log::Info("Flow test: {}x{}", w, h);

    GpuDevice gpu;
    if (!gpu.CreateForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), false)) return 2;
    ID3D11Device* device = gpu.device.Get();
    ID3D11DeviceContext* ctx = gpu.context.Get();
    ComPtr<ID3D11DeviceContext1> ctx1;
    if (FAILED(gpu.context.As(&ctx1))) return 2;

    Target frameA, frameB, truth, gen, blend;
    OpticalFlow flow;
    Interpolator interp;
    GpuProfiler profiler;
    if (!MakeTarget(device, w, h, frameA) || !MakeTarget(device, w, h, frameB) || !MakeTarget(device, w, h, truth) ||
        !MakeTarget(device, w, h, gen) || !MakeTarget(device, w, h, blend) || !flow.Init(device, w, h) ||
        !interp.Init(device) || !profiler.Init(device, ctx)) {
        Log::Error("Flow test: failed to create resources");
        return 2;
    }

    // Промежуточный кадр по потоку; стадии отмечаем для GPU-профайлера
    auto generate = [&](uint64_t tag) {
        profiler.Begin(tag);
        flow.BuildPyramid(ctx, frameA.srv.Get(), 0);
        flow.BuildPyramid(ctx, frameB.srv.Get(), 1);
        profiler.Stamp(0);
        flow.Compute(ctx, 0, 1, 0);
        profiler.Stamp(1);
        flow.Compute(ctx, 1, 0, 1);
        flow.DetectSceneCut(ctx);
        profiler.Stamp(2);
        interp.Interpolate(ctx, frameA.srv.Get(), frameB.srv.Get(), flow.Flow(0), flow.Flow(1), flow.Luma(0),
                           flow.Luma(1), flow.CutState(), flow.HudMask(), flow.GridWidth(), flow.GridHeight(), 0.5f,
                           gen.rtv.Get(), w, h);
        profiler.Stamp(3);
        profiler.End();
    };
    // История для маски HUD: как в живой сессии, маска копится по предыдущим кадрам игры.
    // Прогоняем kHistory пар перед моментом t0 с тем же шагом dt, последняя пара — (t0, t0+dt).
    auto buildHistory = [&](double t0, double dt, int variantB) {
        constexpr int kHistory = 10;
        flow.ResetHudMask(ctx);
        for (int k = kHistory; k >= 1; --k) {
            DrawTestScene(ctx1.Get(), frameA.rtv.Get(), width, height, t0 - k * dt);
            DrawTestScene(ctx1.Get(), frameB.rtv.Get(), width, height, t0 - (k - 1) * dt);
            flow.UpdateHudMask(ctx, frameA.srv.Get(), frameB.srv.Get());
        }
        DrawTestScene(ctx1.Get(), frameA.rtv.Get(), width, height, t0);
        DrawTestScene(ctx1.Get(), frameB.rtv.Get(), width, height, t0 + dt, variantB);
        flow.UpdateHudMask(ctx, frameA.srv.Get(), frameB.srv.Get());
    };

    auto waitProfile = [&](GpuProfiler::Result* r) {
        ctx->Flush();
        for (int i = 0; i < 2000; ++i) {
            if (profiler.Poll(r)) return true;
            Sleep(1);
        }
        return false;
    };

    // Прогрев: первые запуски шейдеров дольше (драйвер докомпилирует их)
    DrawTestScene(ctx1.Get(), frameA.rtv.Get(), width, height, 0.1);
    DrawTestScene(ctx1.Get(), frameB.rtv.Get(), width, height, 0.1 + 1.0 / 30.0);
    for (int i = 0; i < 5; ++i) {
        GpuProfiler::Result r;
        generate(1000 + i);
        waitProfile(&r);
    }

    struct Case {
        double t0, dt;
    };
    std::vector<Case> cases;
    for (const double dt : {1.0 / 30.0, 1.0 / 20.0})  // игра 30 и 20 FPS
        for (int i = 0; i < 8; ++i) cases.push_back({0.6 + i * 0.73, dt});

    double sumGen = 0, sumBlend = 0, sumRepeat = 0;               // PSNR по движущимся пикселям
    double sumGenAll = 0, sumBlendAll = 0;                        // по всему кадру
    double sumStatic = 0;                                         // по неподвижным пикселям
    double sumHud = 0;                                            // в прямоугольниках HUD тестовой сцены
    int falseCuts = 0;                                            // смена сцены там, где её нет
    float maxBad = 0, maxErr = 0;                                 // наибольшие доля «плохих» блоков и ср. ошибка
    double sumStage[4] = {}, sumTotal = 0;
    int timed = 0;
    double sumFracGen = 0, sumFracBlend = 0;  // дробное положение T = 1/3, 2/3 (x3, Auto)
    int fracN = 0;
    // Экстраполяция (низкая задержка): кадр в момент t0 + Δ + kΔ по паре (A, B), рядом — «повтор B»
    // (что видно без сгенерированного кадра в этот момент)
    double sumExtra[2] = {}, sumHoldB[2] = {};
    int extraN = 0;
    for (size_t i = 0; i < cases.size(); ++i) {
        const Case& c = cases[i];
        buildHistory(c.t0, c.dt, 0);
        DrawTestScene(ctx1.Get(), truth.rtv.Get(), width, height, c.t0 + c.dt / 2);
        generate(i);
        interp.Blend(ctx, frameA.srv.Get(), frameB.srv.Get(), 0.5f, blend.rtv.Get(), w, h);

        GpuProfiler::Result r;
        if (waitProfile(&r)) {
            for (int s = 0; s < 4; ++s) sumStage[s] += r.ms[s];
            sumTotal += r.totalMs;
            ++timed;
        }
        float bad = 0, meanErr = 0;
        if (flow.ReadLastCut(ctx, &bad, &meanErr)) ++falseCuts;
        maxBad = std::max(maxBad, bad);
        maxErr = std::max(maxErr, meanErr);

        const auto a = Read(device, ctx, frameA.tex.Get(), w, h);
        const auto b = Read(device, ctx, frameB.tex.Get(), w, h);
        const auto m = Read(device, ctx, truth.tex.Get(), w, h);
        const auto g = Read(device, ctx, gen.tex.Get(), w, h);
        const auto l = Read(device, ctx, blend.tex.Get(), w, h);
        // Движущиеся пиксели: отличаются между A, B или эталоном — там и видна разница методов.
        // Остальные — неподвижные (HUD, рамки): их промежуточный кадр не должен трогать вовсе.
        std::vector<uint8_t> motion(size_t(w) * h), still(size_t(w) * h), hud(size_t(w) * h);
        for (size_t p = 0; p < motion.size(); ++p) {
            motion[p] = memcmp(&a[p * 4], &b[p * 4], 3) != 0 || memcmp(&a[p * 4], &m[p * 4], 3) != 0;
            still[p] = !motion[p];
        }
        // HUD тестовой сцены (см. DrawTestScene): «мини-карта» поверх бегущей шахматки и «строки текста»
        // поверх плывущего фона — с запасом 8 пикселей: ошибки HUD видны как раз на его краях
        auto markHud = [&](int l, int t, int r, int bt) {
            for (int y = std::max(t - 8, 0); y < std::min(bt + 8, height); ++y)
                for (int x = std::max(l - 8, 0); x < std::min(r + 8, width); ++x) hud[size_t(y) * w + x] = 1;
        };
        markHud(20, height - 180, 180, height - 20);
        markHud(width - 220, 20, width - 20, 60);
        markHud(width / 2 - 14, height / 3 - 14, width / 2 + 14, height / 3 + 14);  // прицел

        const double pg = Psnr(g, m, motion), pl = Psnr(l, m, motion), pr = Psnr(a, m, motion);
        const double pgAll = Psnr(g, m, {}), plAll = Psnr(l, m, {});
        const double pStill = Psnr(g, m, still);
        const double pHud = Psnr(g, m, hud);
        sumStatic += pStill;
        sumHud += pHud;
        sumGen += pg;
        sumBlend += pl;
        sumRepeat += pr;
        sumGenAll += pgAll;
        sumBlendAll += plAll;
        Log::Info("case {:2}: t0 {:.2f} s, game {:.0f} FPS | PSNR moving pixels: flow {:.2f} dB, blend {:.2f}, "
                  "repeat {:.2f} | whole frame: flow {:.2f}, blend {:.2f} | static pixels: flow {:.2f} | HUD: flow "
                  "{:.2f} | bad blocks {:.1f}%, mean block error {:.3f}",
                  i, c.t0, 1.0 / c.dt, pg, pl, pr, pgAll, plAll, pStill, pHud, bad * 100.0f, meanErr);

        // Дробное положение (x3, Auto): тот же поток пары, другие эталоны — в моменты t0 + Δ/3 и t0 + 2Δ/3
        if (c.dt < 0.04) {
            double fg[2] = {}, fl[2] = {};
            for (int k = 1; k <= 2; ++k) {
                const float tk = float(k) / 3.0f;
                DrawTestScene(ctx1.Get(), truth.rtv.Get(), width, height, c.t0 + c.dt * tk);
                interp.Interpolate(ctx, frameA.srv.Get(), frameB.srv.Get(), flow.Flow(0), flow.Flow(1), flow.Luma(0),
                                   flow.Luma(1), flow.CutState(), flow.HudMask(), flow.GridWidth(), flow.GridHeight(),
                                   tk, gen.rtv.Get(), w, h);
                interp.Blend(ctx, frameA.srv.Get(), frameB.srv.Get(), tk, blend.rtv.Get(), w, h);
                const auto mt = Read(device, ctx, truth.tex.Get(), w, h);
                const auto gt = Read(device, ctx, gen.tex.Get(), w, h);
                const auto lt = Read(device, ctx, blend.tex.Get(), w, h);
                std::vector<uint8_t> mov(size_t(w) * h);
                for (size_t p = 0; p < mov.size(); ++p)
                    mov[p] = memcmp(&a[p * 4], &b[p * 4], 3) != 0 || memcmp(&a[p * 4], &mt[p * 4], 3) != 0;
                fg[k - 1] = Psnr(gt, mt, mov);
                fl[k - 1] = Psnr(lt, mt, mov);
                sumFracGen += fg[k - 1];
                sumFracBlend += fl[k - 1];
                ++fracN;
            }
            Log::Info("case {:2}: fractional T | PSNR moving pixels at T = 1/3: flow {:.2f} dB, blend {:.2f} | "
                      "T = 2/3: flow {:.2f} dB, blend {:.2f}",
                      i, fg[0], fl[0], fg[1], fl[1]);

            double ex[2] = {}, hb[2] = {};
            const float ts[2] = {2.0f, 1.5f};  // при T = 2 позиции сцены целые (при 1.5 эталон округлён на пиксель)
            for (int k = 0; k < 2; ++k) {
                DrawTestScene(ctx1.Get(), truth.rtv.Get(), width, height, c.t0 + c.dt * ts[k]);
                interp.Interpolate(ctx, frameA.srv.Get(), frameB.srv.Get(), flow.Flow(0), flow.Flow(1), flow.Luma(0),
                                   flow.Luma(1), flow.CutState(), flow.HudMask(), flow.GridWidth(), flow.GridHeight(),
                                   ts[k], gen.rtv.Get(), w, h);
                const auto mt = Read(device, ctx, truth.tex.Get(), w, h);
                const auto gt = Read(device, ctx, gen.tex.Get(), w, h);
                std::vector<uint8_t> mov(size_t(w) * h);
                for (size_t p = 0; p < mov.size(); ++p)
                    mov[p] = memcmp(&b[p * 4], &mt[p * 4], 3) != 0 || memcmp(&a[p * 4], &b[p * 4], 3) != 0;
                if (i == 0 && k == 0) {
                    SaveTexturePng(device, ctx, gen.tex.Get(), logDir / "flowtest_7_extrapolated.png");
                    SaveTexturePng(device, ctx, truth.tex.Get(), logDir / "flowtest_8_extrapolated_truth.png");
                }
                ex[k] = Psnr(gt, mt, mov);
                hb[k] = Psnr(b, mt, mov);
                sumExtra[k] += ex[k];
                sumHoldB[k] += hb[k];
            }
            ++extraN;
            Log::Info("case {:2}: extrapolation | PSNR moving pixels at T = 2.0: flow {:.2f} dB, hold B {:.2f} | "
                      "T = 1.5: flow {:.2f} dB, hold B {:.2f}",
                      i, ex[0], hb[0], ex[1], hb[1]);
        }

        if (i == 0) {
            SaveTexturePng(device, ctx, frameA.tex.Get(), logDir / "flowtest_1_a.png");
            SaveTexturePng(device, ctx, gen.tex.Get(), logDir / "flowtest_2_flow.png");
            SaveTexturePng(device, ctx, truth.tex.Get(), logDir / "flowtest_3_truth.png");
            SaveTexturePng(device, ctx, blend.tex.Get(), logDir / "flowtest_4_blend.png");
            SaveTexturePng(device, ctx, frameB.tex.Get(), logDir / "flowtest_5_b.png");
        }
    }

    // Смены сцены: B — «другая локация». Ожидаем, что это распознано и промежуточный кадр — ровно A
    int cutsDetected = 0, cutsExact = 0;
    const int cutCases = 4;
    for (int i = 0; i < cutCases; ++i) {
        const double t0 = 0.9 + i * 1.1;
        buildHistory(t0, 1.0 / 30.0, 1);
        generate(100 + i);
        GpuProfiler::Result r;
        waitProfile(&r);
        float bad = 0, meanErr = 0;
        const bool cut = flow.ReadLastCut(ctx, &bad, &meanErr);
        const auto a = Read(device, ctx, frameA.tex.Get(), w, h);
        const auto g = Read(device, ctx, gen.tex.Get(), w, h);
        const bool exact = Psnr(g, a, {}) >= 99.0;
        cutsDetected += cut;
        cutsExact += exact;
        Log::Info("scene cut {}: detected {}, bad blocks {:.1f}%, mean block error {:.3f}, generated frame = frame A: {}",
                  i, cut ? "yes" : "NO", bad * 100.0f, meanErr, exact ? "yes" : "no");
        if (i == 0) SaveTexturePng(device, ctx, gen.tex.Get(), logDir / "flowtest_6_cut.png");
    }

    const double n = double(cases.size());
    const double gen_ = sumGen / n, blend_ = sumBlend / n, still_ = sumStatic / n, hud_ = sumHud / n;
    Log::Info("FLOW TEST RESULT: PSNR moving pixels: flow {:.2f} dB, blend {:.2f} dB, repeat {:.2f} dB | "
              "whole frame: flow {:.2f} dB, blend {:.2f} dB",
              gen_, blend_, sumRepeat / n, sumGenAll / n, sumBlendAll / n);
    if (timed > 0)
        Log::Info("FLOW TEST RESULT: GPU per generated frame {:.3f} ms = pyramids {:.3f} + flow A→B {:.3f} + "
                  "flow B→A {:.3f} + interpolation {:.3f} ({}x{}, {} levels)",
                  sumTotal / timed, sumStage[0] / timed, sumStage[1] / timed, sumStage[2] / timed,
                  sumStage[3] / timed, w, h, flow.Levels());
    Log::Info("FLOW TEST RESULT: static pixels: flow {:.2f} dB, HUD areas: flow {:.2f} dB (99 = untouched)", still_,
              hud_);
    Log::Info("FLOW TEST RESULT: scene cuts detected {} of {} (generated frame = A in {}), false detections {} of {} "
              "(max in normal cases: bad blocks {:.1f}%, mean block error {:.3f})",
              cutsDetected, cutCases, cutsExact, falseCuts, cases.size(), maxBad * 100.0f, maxErr);
    const double fracGen = fracN ? sumFracGen / fracN : 0.0, fracBlend = fracN ? sumFracBlend / fracN : 0.0;
    Log::Info("FLOW TEST RESULT: fractional position (x3, Auto), moving pixels at T = 1/3 and 2/3: flow {:.2f} dB, "
              "blend {:.2f} dB ({} frames)",
              fracGen, fracBlend, fracN);
    if (extraN > 0)
        Log::Info("FLOW TEST RESULT: extrapolation (low latency), moving pixels: T = 2.0 flow {:.2f} dB vs hold B "
                  "{:.2f} dB | T = 1.5 flow {:.2f} dB vs hold B {:.2f} dB ({} cases)",
                  sumExtra[0] / extraN, sumHoldB[0] / extraN, sumExtra[1] / extraN, sumHoldB[1] / extraN, extraN);
    const bool flowOk = gen_ > blend_ + 3.0 && fracGen > fracBlend + 3.0;
    // HUD: зоны HUD тестовой сцены (с запасом 8 пикселей). До маски HUD (этап 3) здесь было 33.3 дБ.
    // «Неподвижные пиксели» в целом — только для сведения: туда попадают и однотонные куски движущегося
    // фона, совпавшие в двух кадрах случайно.
    const bool hudOk = hud_ >= 35.0;
    const bool cutsOk = cutsDetected == cutCases && cutsExact == cutCases && falseCuts == 0;
    const bool ok = flowOk && hudOk && cutsOk;
    Log::Info("FLOW TEST RESULT: {}{}{}{}", ok ? "OK" : "PROBLEMS:", flowOk ? "" : " flow not clearly better than blend;",
              hudOk ? "" : " HUD areas are changed;", cutsOk ? "" : " scene cut detection is wrong;");
    return ok ? 0 : 1;
}
