// Кольцо GPU-текстур для захваченных кадров.
//
// Поток захвата пишет в свободный слот, рендер-поток берёт самый свежий кадр
// (а с этапа 2 — два последних: F(n-1) и F(n)).
//
// Текстуры общие для двух D3D11-устройств (захвата и рендера) и защищены keyed mutex:
//   захват:  BeginWrite → копия в CaptureTexture(slot) → EndWrite
//   рендер:  AcquireLatest → BeginRead → чтение Texture(slot) → EndRead → … → Release
// Keyed mutex гарантирует порядок работы GPU между устройствами.
// Кадры никогда не попадают в оперативную память.
#pragma once

#include "common/Common.h"

#include <d3d11.h>
#include <dxgi.h>

#include <mutex>

struct FrameMeta {
    uint64_t frameId = 0;    // номер кадра с начала сессии (1, 2, 3…)
    int64_t captureQpc = 0;  // когда кадр появился бы на экране без нас (метка DWM)
    int64_t arrivalQpc = 0;  // когда его получил наш поток захвата
};

class FrameRing {
public:
    // Рендер-поток держит до трёх кадров (режиму Auto нужны три последних), захвату нужен ещё
    // хотя бы один свободный слот и один под самый свежий, ещё не взятый кадр
    static constexpr int kSlots = 5;

    FrameRing() = default;
    FrameRing(const FrameRing&) = delete;
    FrameRing& operator=(const FrameRing&) = delete;
    ~FrameRing() { Reset(); }

    bool Init(ID3D11Device* renderDevice, ID3D11Device* captureDevice, UINT width, UINT height, DXGI_FORMAT format);
    void Reset();

    // ---- Писатель (поток захвата) ----
    int BeginWrite();                         // свободный слот (его mutex уже захвачен) или -1
    ID3D11Texture2D* CaptureTexture(int slot) const { return slots_[slot].captureTex.Get(); }
    // Отпустить mutex и опубликовать кадр. publish = false — кадр оказался повтором
    // предыдущего (см. DuplicateFilter): слот просто освобождается.
    void EndWrite(int slot, FrameMeta meta, bool publish = true);

    // ---- Читатель (рендер-поток) ----
    // Самый свежий кадр; слот «закрепляется» за читателем до Release (захват его не перезапишет).
    // Возвращает -1, если кадров ещё не было.
    int AcquireLatest(FrameMeta* meta);
    // Следующий по порядку кадр после afterId (самый старый из более новых, ещё лежащих в кольце);
    // −1 — новее нет. Так рендер-поток не теряет кадры, когда захват отдал два за одно обновление экрана
    // (иначе ровная шкала времени кадров видела «пропуск» и начиналась заново).
    int AcquireNext(uint64_t afterId, FrameMeta* meta);
    void Release(int slot);
    // Перед командами GPU, читающими Texture(slot), — BeginRead, после — EndRead
    bool BeginRead(int slot);
    void EndRead(int slot);
    ID3D11Texture2D* Texture(int slot) const { return slots_[slot].tex.Get(); }
    ID3D11ShaderResourceView* Srv(int slot) const { return slots_[slot].srv.Get(); }  // для шейдеров

    HANDLE NewFrameEvent() const { return newFrameEvent_; }  // взводится при каждом новом кадре
    uint64_t PublishedCount() const;
    UINT Width() const { return width_; }
    UINT Height() const { return height_; }

private:
    struct Slot {
        ComPtr<ID3D11Texture2D> tex;  // на устройстве рендера
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<IDXGIKeyedMutex> renderMutex;
        ComPtr<ID3D11Texture2D> captureTex;  // тот же ресурс, открытый на устройстве захвата
        ComPtr<IDXGIKeyedMutex> captureMutex;
        FrameMeta meta;
        bool writing = false;
        int readers = 0;
    };

    mutable std::mutex mutex_;
    Slot slots_[kSlots];
    int latest_ = -1;
    uint64_t nextId_ = 1;
    HANDLE newFrameEvent_ = nullptr;
    UINT width_ = 0, height_ = 0;
};
