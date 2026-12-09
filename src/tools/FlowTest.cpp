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
        profiler.Stamp(2);
        interp.Interpolate(ctx, frameA.srv.Get(), frameB.srv.Get(), flow.Flow(0), flow.Flow(1), flow.Luma(0),
                           flow.Luma(1), flow.GridWidth(), flow.GridHeight(), 0.5f, gen.rtv.Get(), w, h);
        profiler.Stamp(3);
        profiler.End();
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
    double sumStage[4] = {}, sumTotal = 0;
    int timed = 0;
    for (size_t i = 0; i < cases.size(); ++i) {
        const Case& c = cases[i];
        DrawTestScene(ctx1.Get(), frameA.rtv.Get(), width, height, c.t0);
        DrawTestScene(ctx1.Get(), frameB.rtv.Get(), width, height, c.t0 + c.dt);
        DrawTestScene(ctx1.Get(), truth.rtv.Get(), width, height, c.t0 + c.dt / 2);
        generate(i);
        interp.Blend(ctx, frameA.srv.Get(), frameB.srv.Get(), 0.5f, blend.rtv.Get(), w, h);

        GpuProfiler::Result r;
        if (waitProfile(&r)) {
            for (int s = 0; s < 4; ++s) sumStage[s] += r.ms[s];
            sumTotal += r.totalMs;
            ++timed;
        }

        const auto a = Read(device, ctx, frameA.tex.Get(), w, h);
        const auto b = Read(device, ctx, frameB.tex.Get(), w, h);
        const auto m = Read(device, ctx, truth.tex.Get(), w, h);
        const auto g = Read(device, ctx, gen.tex.Get(), w, h);
        const auto l = Read(device, ctx, blend.tex.Get(), w, h);
        // Движущиеся пиксели: отличаются между A, B или эталоном — там и видна разница методов
        std::vector<uint8_t> motion(size_t(w) * h);
        for (size_t p = 0; p < motion.size(); ++p)
            motion[p] = memcmp(&a[p * 4], &b[p * 4], 3) != 0 || memcmp(&a[p * 4], &m[p * 4], 3) != 0;

        const double pg = Psnr(g, m, motion), pl = Psnr(l, m, motion), pr = Psnr(a, m, motion);
        const double pgAll = Psnr(g, m, {}), plAll = Psnr(l, m, {});
        sumGen += pg;
        sumBlend += pl;
        sumRepeat += pr;
        sumGenAll += pgAll;
        sumBlendAll += plAll;
        Log::Info("case {:2}: t0 {:.2f} s, game {:.0f} FPS | PSNR moving pixels: flow {:.2f} dB, blend {:.2f}, "
                  "repeat {:.2f} | whole frame: flow {:.2f}, blend {:.2f}",
                  i, c.t0, 1.0 / c.dt, pg, pl, pr, pgAll, plAll);

        if (i == 0) {
            SaveTexturePng(device, ctx, frameA.tex.Get(), logDir / "flowtest_1_a.png");
            SaveTexturePng(device, ctx, gen.tex.Get(), logDir / "flowtest_2_flow.png");
            SaveTexturePng(device, ctx, truth.tex.Get(), logDir / "flowtest_3_truth.png");
            SaveTexturePng(device, ctx, blend.tex.Get(), logDir / "flowtest_4_blend.png");
            SaveTexturePng(device, ctx, frameB.tex.Get(), logDir / "flowtest_5_b.png");
        }
    }

    const double n = double(cases.size());
    const double gen_ = sumGen / n, blend_ = sumBlend / n;
    Log::Info("FLOW TEST RESULT: PSNR moving pixels: flow {:.2f} dB, blend {:.2f} dB, repeat {:.2f} dB | "
              "whole frame: flow {:.2f} dB, blend {:.2f} dB",
              gen_, blend_, sumRepeat / n, sumGenAll / n, sumBlendAll / n);
    if (timed > 0)
        Log::Info("FLOW TEST RESULT: GPU per generated frame {:.3f} ms = pyramids {:.3f} + flow A→B {:.3f} + "
                  "flow B→A {:.3f} + interpolation {:.3f} ({}x{}, {} levels)",
                  sumTotal / timed, sumStage[0] / timed, sumStage[1] / timed, sumStage[2] / timed,
                  sumStage[3] / timed, w, h, flow.Levels());
    const bool ok = gen_ > blend_ + 3.0;
    Log::Info("FLOW TEST RESULT: {}", ok ? "OK" : "FLOW IS NOT CLEARLY BETTER THAN BLEND");
    return ok ? 0 : 1;
}
