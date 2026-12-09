// ElmujaFGen — генератор кадров поверх окна игры.
// Этап 1: захват окна и вывод в оверлей 1:1 с замером добавленной задержки.
// Этап 2: фильтр повторных кадров, x2 (промежуточный кадр — смешивание), пейсинг, GPU-таймстемпы.
//
// Ничего не внедряется в процесс игры: только захват экрана (DDA/WGC) и своё окно поверх.

#include "app/App.h"

#include <objbase.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const CommandLine cmd = CommandLine::Parse();
    if (cmd.sceneOnly) return RunTestSceneProcess(cmd);  // служебный процесс самопроверки, без трея
    if (cmd.flowTest) return RunFlowTestProcess(cmd);    // стенд качества интерполяции, без окон

    // Только один экземпляр: два оверлея друг на друге ни к чему
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\ElmujaFGen.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"ElmujaFGen is already running — look for its icon in the tray.", L"ElmujaFGen", MB_ICONINFORMATION);
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    // Главный поток — STA (трей, ShellExecute). WinRT-захват живёт в рендер-потоке (MTA).
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    App app;
    const int code = app.Run(cmd);

    if (SUCCEEDED(coHr)) CoUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return code;
}
