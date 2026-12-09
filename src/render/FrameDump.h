// Диагностика (--diag-dump): сохранить кадр в PNG, чтобы глазами проверить генерацию.
// Медленно — копия кадра в оперативную память и кодирование PNG, — поэтому только для отладки.
#pragma once

#include <d3d11.h>

#include <filesystem>

// tex — текстура BGRA8 (кадр игры или back buffer). Поток должен быть инициализирован для COM.
bool SaveTexturePng(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex,
                    const std::filesystem::path& file);
