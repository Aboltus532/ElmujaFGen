// Окно, которое мы захватываем («цель»), и его геометрия на экране.
#pragma once

#include <windows.h>

#include <string>

struct TargetInfo {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring exeName;  // имя exe, например GTA5.exe
    std::wstring title;    // заголовок окна

    HMONITOR monitor = nullptr;
    RECT monitorRect{};  // границы монитора на рабочем столе
    RECT frameBounds{};  // видимые границы окна (именно их захватывает WGC)
    RECT captureRect{};  // клиентская область ∩ монитор — её и показываем 1:1

    int Width() const { return captureRect.right - captureRect.left; }
    int Height() const { return captureRect.bottom - captureRect.top; }
    bool SameGeometry(const TargetInfo& o) const;
};

// Заполняет TargetInfo. Возвращает false, если окно не подходит
// (рабочий стол, окно самого ElmujaFGen, свёрнуто…), причина — в whyNot.
//
// Важно для античита: к процессу игры обращаемся только с правом
// PROCESS_QUERY_LIMITED_INFORMATION, чтобы узнать имя exe (так же делает Диспетчер задач).
bool QueryTarget(HWND hwnd, TargetInfo& out, std::wstring* whyNot = nullptr);
