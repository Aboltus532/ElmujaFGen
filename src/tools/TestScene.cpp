#include "tools/TestScene.h"

#include "common/Common.h"
#include "common/Log.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace {

LRESULT CALLBACK TestSceneWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Прямоугольник, обрезанный по размеру кадра
D3D11_RECT ClipRect(int l, int t, int r, int b, int w, int h) {
    return D3D11_RECT{std::clamp(l, 0, w), std::clamp(t, 0, h), std::clamp(r, 0, w), std::clamp(b, 0, h)};
}

void Fill(ID3D11DeviceContext1* ctx, ID3D11RenderTargetView* rtv, const float (&color)[4],
          const std::vector<D3D11_RECT>& rects) {
    if (!rects.empty()) ctx->ClearView(rtv, color, rects.data(), UINT(rects.size()));
}

}  // namespace

// Рисуем без шейдеров: ClearView умеет заливать список прямоугольников.
// Пурпурный цвет не используем — он зарезервирован под маркер самопроверки.
void DrawTestScene(ID3D11DeviceContext1* ctx, ID3D11RenderTargetView* rtv, int w, int h, double t, int variant) {
    const float background[4] = {variant ? 0.30f : 0.12f, variant ? 0.10f : 0.13f, variant ? 0.08f : 0.18f, 1};
    const uint32_t seed = uint32_t(variant) * 0x9E3779B9u;  // «другая локация» — другой узор плиток
    ctx->ClearView(rtv, background, nullptr, 0);
    const int bandTop = h * 2 / 3;

    // 0) «Текстура» фона в верхних двух третях: поле плиток разных оттенков, плывущее по диагонали
    //    (240 и 90 пикселей в секунду — как поворот камеры), как фон в настоящей игре. Оптическому потоку нужно за что-то
    //    цепляться: на однотонном фоне любой сдвиг выглядит одинаково. Полоса и квадрат едут поверх —
    //    заодно проверяются перекрытия.
    {
        const int tile = 24;
        const int ox = int(t * 240.0), oy = int(t * 90.0);
        const int sx = ox % tile, sy = oy % tile, baseCol = ox / tile, baseRow = oy / tile;
        static const float palette[6][4] = {{0.16f, 0.18f, 0.26f, 1}, {0.28f, 0.20f, 0.18f, 1},
                                            {0.20f, 0.30f, 0.22f, 1}, {0.33f, 0.33f, 0.36f, 1},
                                            {0.10f, 0.11f, 0.14f, 1}, {0.38f, 0.29f, 0.14f, 1}};
        std::vector<D3D11_RECT> rects[6];
        for (int row = -1; row * tile + sy < bandTop; ++row)
            for (int col = -1; col * tile + sx < w; ++col) {
                const int x = col * tile + sx, y = row * tile + sy;
                // Цвет плитки зависит от её «мирового» номера — плитка едет вместе со своим цветом
                const uint32_t hash = (uint32_t(col - baseCol) * 73856093u ^ uint32_t(row - baseRow) * 19349663u) + seed;
                rects[(hash >> 7) % 6].push_back(ClipRect(x, y, x + tile, y + tile, w, bandTop));
            }
        for (int i = 0; i < 6; ++i) {
            const float lift = variant ? 0.35f : 0.0f;  // «другая локация» — заметно светлее
            const float c[4] = {palette[i][0] + lift, palette[i][1] + lift, palette[i][2] + lift, 1};
            Fill(ctx, rtv, c, rects[i]);
        }
    }

    // 1) Бегущая «шахматка» в нижней трети — много мелких деталей для оптического потока
    const int cell = 40;
    const int scroll = int(std::fmod(t * 120.0 + variant * 40.0, cell * 2.0));  // 120 пикселей в секунду
    std::vector<D3D11_RECT> checker;
    for (int row = 0; bandTop + row * cell < h; ++row)
        for (int col = -2; col * cell < w + cell; ++col) {
            if (((row + col) & 1) != 0) continue;
            const int x = col * cell + scroll;
            const int y = bandTop + row * cell;
            checker.push_back(ClipRect(x, y, x + cell, y + cell, w, h));
        }
    const float checkerColor[4] = {variant ? 0.20f : 0.75f, variant ? 0.35f : 0.75f, variant ? 0.60f : 0.70f, 1};
    Fill(ctx, rtv, checkerColor, checker);

    // 2) Белая вертикальная полоса: туда-обратно за 4 секунды
    const double to = t + variant * 2.3;  // в «другой локации» объекты в других местах
    const double phase = std::fmod(to / 4.0, 1.0);
    const double tri = phase < 0.5 ? phase * 2.0 : 2.0 - phase * 2.0;
    const int barX = int(tri * (w - 24));
    const float white[4] = {1, 1, 1, 1};
    Fill(ctx, rtv, white, {ClipRect(barX, 0, barX + 24, bandTop, w, h)});

    // 3) Оранжевый квадрат движется по кругу
    const int cx = int(w / 2 + std::cos(to * 1.5) * h / 4);
    const int cy = int(h / 3 + std::sin(to * 1.5) * h / 5);
    const float orange[4] = {1.0f, 0.55f, 0.1f, 1};
    Fill(ctx, rtv, orange, {ClipRect(cx - 35, cy - 35, cx + 35, cy + 35, w, h)});

    // 4) Статичный «HUD»: рамка «миникарты» поверх бегущей шахматки, «строки текста» справа вверху
    //    и прицел в центре — через него пролетают полоса и квадрат, под ним панорамирует фон
    const float green[4] = {0.2f, 0.8f, 0.3f, 1};
    const float dark[4] = {0.05f, 0.06f, 0.05f, 1};
    Fill(ctx, rtv, green, {ClipRect(20, h - 180, 180, h - 20, w, h)});
    Fill(ctx, rtv, dark, {ClipRect(24, h - 176, 176, h - 24, w, h)});
    Fill(ctx, rtv, white,
         {ClipRect(w - 220, 20, w - 20, 28, w, h), ClipRect(w - 220, 36, w - 60, 44, w, h),
          ClipRect(w - 220, 52, w - 100, 60, w, h)});
    const int mx = w / 2, my = h / 3;
    Fill(ctx, rtv, green,
         {ClipRect(mx - 14, my - 2, mx - 4, my + 2, w, h), ClipRect(mx + 4, my - 2, mx + 14, my + 2, w, h),
          ClipRect(mx - 2, my - 14, mx + 2, my - 4, w, h), ClipRect(mx - 2, my + 4, mx + 2, my + 14, w, h)});
}

bool TestScene::Start(double fps, int width, int height, int gpuLoad) {
    Stop();
    stop_ = false;
    std::promise<HWND> ready;
    std::future<HWND> result = ready.get_future();
    thread_ = std::thread(&TestScene::ThreadMain, this, fps, width, height, gpuLoad, std::move(ready));
    hwnd_ = result.get();
    if (!hwnd_) {
        thread_.join();
        return false;
    }
    return true;
}

void TestScene::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    hwnd_ = nullptr;
}

void TestScene::ThreadMain(double fps, int width, int height, int gpuLoad, std::promise<HWND> ready) {
    SetThreadDescription(GetCurrentThread(), L"ElmujaFGen: test scene");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestSceneWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kTestSceneClass;
    RegisterClassExW(&wc);  // повторная регистрация вернёт ошибку «уже есть» — это нормально

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r{0, 0, width, height};
    AdjustWindowRect(&r, style, FALSE);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int winW = r.right - r.left, winH = r.bottom - r.top;
    const int x = work.left + (work.right - work.left - winW) / 2;
    const int y = work.top + (work.bottom - work.top - winH) / 2;

    const std::wstring title = std::format(L"ElmujaFGen — test scene ({:.1f} FPS)", fps);
    HWND hwnd = CreateWindowExW(0, kTestSceneClass, title.c_str(), style, x, y, winW, winH, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) {
        Log::Error("Test scene: CreateWindowEx: error {}", GetLastError());
        ready.set_value(nullptr);
        return;
    }
    ShowWindow(hwnd, SW_SHOW);

    // Своё D3D11-устройство — как у настоящей игры
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                   &device, nullptr, &context);
    ComPtr<ID3D11DeviceContext1> ctx1;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (SUCCEEDED(hr)) hr = context.As(&ctx1);
    if (SUCCEEDED(hr)) {
        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        device.As(&dxgiDevice);
        dxgiDevice->GetAdapter(&adapter);
        adapter->GetParent(IID_PPV_ARGS(&factory));

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = UINT(width);
        desc.Height = UINT(height);
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        hr = factory->CreateSwapChainForHwnd(device.Get(), hwnd, &desc, nullptr, nullptr, &swapChain);
    }
    if (SUCCEEDED(hr)) {
        ComPtr<ID3D11Texture2D> backBuffer;
        swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
        hr = device->CreateRenderTargetView(backBuffer.Get(), nullptr, &rtv);
    }
    if (FAILED(hr)) {
        Log::Error("Test scene: failed to create D3D11: {}", HrToString(hr));
        DestroyWindow(hwnd);
        ready.set_value(nullptr);
        return;
    }

    // Нагрузка на GPU: две текстуры 4096x4096 (по 64 МБ), которые каждый кадр копируются
    // друг в друга gpuLoad раз. Копии драйвер не выбрасывает (в отличие от повторных очисток),
    // и они занимают ту же очередь видеокарты, что и рендер настоящей игры.
    ComPtr<ID3D11Texture2D> loadTex[2];
    if (gpuLoad > 0) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = 4096;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        // Заполняем шумом: пустые текстуры видеокарта сжимает, и их копии почти ничего не стоят
        std::vector<uint32_t> noise(size_t(td.Width) * td.Height);
        uint32_t seed = 12345;
        for (uint32_t& px : noise) px = seed = seed * 1664525u + 1013904223u;
        const D3D11_SUBRESOURCE_DATA init{noise.data(), td.Width * 4, 0};
        for (auto& t : loadTex)
            if (FAILED(device->CreateTexture2D(&td, &init, &t))) gpuLoad = 0;
    }

    // Высокоточный таймер, чтобы держать ровно заданный FPS
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

    running_ = true;
    ready.set_value(hwnd);
    Log::Info("Test scene: {}x{}, {:.1f} FPS, GPU load: {}", width, height, fps,
              gpuLoad > 0 ? std::format("{} copies of 64 MB per frame", gpuLoad) : std::string("none"));

    const int64_t start = QpcNow();
    const int64_t interval = MsToQpc(1000.0 / fps);
    int64_t next = start;
    int framesInReport = 0, reports = 0;
    int64_t reportStart = start;

    while (!stop_ && IsWindow(hwnd)) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindow(hwnd)) break;

        // Ждём момент следующего кадра (по сетке, без накопления ошибки)
        next += interval;
        const int64_t now = QpcNow();
        if (next < now - interval) next = now;  // сильно отстали (окно таскали) — не догоняем
        if (next > now) {
            LARGE_INTEGER due;
            due.QuadPart = -int64_t(QpcToMs(next - now) * 10000.0);  // относительное время в 100 нс
            SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
            WaitForSingleObject(timer, 1000);
        }

        for (int i = 0; i < gpuLoad; ++i) context->CopyResource(loadTex[i & 1].Get(), loadTex[(i + 1) & 1].Get());
        DrawTestScene(ctx1.Get(), rtv.Get(), width, height, QpcToMs(QpcNow() - start) / 1000.0);
        swapChain->Present(0, 0);  // без VSync: темп задаём сами

        // Контроль: реальная частота сцены (первые несколько отчётов)
        ++framesInReport;
        const double reportMs = QpcToMs(QpcNow() - reportStart);
        if (reports < 4 && reportMs >= 2000.0) {
            Log::Info("Test scene: actual {:.1f} FPS", framesInReport * 1000.0 / reportMs);
            ++reports;
            framesInReport = 0;
            reportStart = QpcNow();
        }
    }

    if (timer) CloseHandle(timer);
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    running_ = false;
    Log::Info("Test scene closed");
}
