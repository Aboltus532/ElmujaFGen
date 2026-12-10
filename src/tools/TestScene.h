// Тестовая «игра»: окно с движущимися фигурами и статичным «HUD».
//
// Рисует с заданной частотой (по умолчанию 37.5 FPS — половина от 75 Гц), положение фигур
// зависит только от времени. Нужна, чтобы проверять захват, задержку и плавность без
// запуска настоящей игры, а на этапах 3–4 — качество интерполяции и маски HUD.
#pragma once

#include <windows.h>

#include <atomic>
#include <future>
#include <thread>

inline constexpr wchar_t kTestSceneClass[] = L"ElmujaFGenTestScene";

struct ID3D11DeviceContext1;
struct ID3D11RenderTargetView;

// Кадр тестовой сцены на момент t секунд (положение всего зависит только от времени).
// Рисует и окно сцены, и стенд качества интерполяции (--flow-test): там по нему строится эталонный
// промежуточный кадр. variant ≠ 0 — «другая локация» (другие цвета и узор фона): для проверки смены сцены.
void DrawTestScene(ID3D11DeviceContext1* ctx, ID3D11RenderTargetView* rtv, int w, int h, double t, int variant = 0);

class TestScene {
public:
    TestScene() = default;
    TestScene(const TestScene&) = delete;
    TestScene& operator=(const TestScene&) = delete;
    ~TestScene() { Stop(); }

    // gpuLoad > 0 — искусственная нагрузка на видеокарту (столько копий 64 МБ на кадр),
    // чтобы сцена вела себя как тяжёлая игра, упёршаяся в GPU
    bool Start(double fps, int width, int height, int gpuLoad = 0);
    void Stop();
    bool IsRunning() const { return running_; }
    HWND Hwnd() const { return hwnd_; }

private:
    void ThreadMain(double fps, int width, int height, int gpuLoad, std::promise<HWND> ready);

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::atomic<HWND> hwnd_{nullptr};
};
