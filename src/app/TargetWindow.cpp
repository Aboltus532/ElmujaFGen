#include "app/TargetWindow.h"

#include "tools/TestScene.h"

#include <dwmapi.h>

#include <cwchar>
#include <filesystem>

bool TargetInfo::SameGeometry(const TargetInfo& o) const {
    return monitor == o.monitor && EqualRect(&captureRect, &o.captureRect) && EqualRect(&frameBounds, &o.frameBounds);
}

bool QueryTarget(HWND hwnd, TargetInfo& out, std::wstring* whyNot) {
    auto fail = [&](const wchar_t* why) {
        if (whyNot) *whyNot = why;
        return false;
    };

    if (!hwnd || !IsWindow(hwnd)) return fail(L"Window not found.");

    // Отсекаем рабочий стол, панель задач и собственные окна (кроме тестовой сцены)
    wchar_t cls[256] = {};
    GetClassNameW(hwnd, cls, 256);
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0)
        return fail(L"This is the desktop or the taskbar. Switch to the game window first.");
    if (wcsncmp(cls, L"ElmujaFGen", 10) == 0 && wcscmp(cls, kTestSceneClass) != 0)
        return fail(L"This is an ElmujaFGen window.");
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return fail(L"The window is hidden or minimized.");

    // Клиентская область в экранных координатах (физические пиксели — у нас Per-Monitor V2)
    RECT client{};
    GetClientRect(hwnd, &client);
    POINT topLeft{0, 0};
    ClientToScreen(hwnd, &topLeft);
    const RECT clientScreen{topLeft.x, topLeft.y, topLeft.x + client.right, topLeft.y + client.bottom};

    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);

    RECT capture{};
    if (!IntersectRect(&capture, &clientScreen, &mi.rcMonitor)) return fail(L"The window is outside the monitor.");
    if (capture.right - capture.left < 64 || capture.bottom - capture.top < 64) return fail(L"The window is too small.");

    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))))
        GetWindowRect(hwnd, &frame);

    out = {};
    out.hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &out.pid);
    out.monitor = monitor;
    out.monitorRect = mi.rcMonitor;
    out.frameBounds = frame;
    out.captureRect = capture;

    wchar_t title[256] = {};
    GetWindowTextW(hwnd, title, 256);
    out.title = title;

    // Имя exe — только «лёгкий» хэндл на чтение информации о процессе
    if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, out.pid)) {
        wchar_t path[MAX_PATH * 2] = {};
        DWORD size = DWORD(std::size(path));
        if (QueryFullProcessImageNameW(process, 0, path, &size))
            out.exeName = std::filesystem::path(path).filename().wstring();
        CloseHandle(process);
    }
    if (out.exeName.empty()) out.exeName = L"(unknown)";
    return true;
}
