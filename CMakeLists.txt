cmake_minimum_required(VERSION 3.25)
project(ElmujaFGen VERSION 0.5.2 LANGUAGES CXX)

# --- Общие настройки компилятора ---
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Статическая CRT: один exe без лишних DLL рядом (триплет vcpkg x64-windows-static)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# --- Зависимости из vcpkg ---
find_package(imgui CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

# --- Исходники ---
file(GLOB_RECURSE FG_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/*.cpp
    ${CMAKE_SOURCE_DIR}/src/*.h)

# --- Шейдеры: fxc из Windows SDK компилирует их при сборке в заголовки с байткодом ---
# Ошибка в шейдере видна сразу при сборке, а не при запуске; exe не зависит от компилятора шейдеров.
file(GLOB FG_FXC_CANDIDATES "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/fxc.exe")
list(SORT FG_FXC_CANDIDATES COMPARE NATURAL ORDER DESCENDING)  # самый новый SDK — первым
find_program(FXC fxc REQUIRED
    HINTS "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
          ${FG_FXC_CANDIDATES})

set(FG_SHADER_OUT ${CMAKE_BINARY_DIR}/generated/shaders)
set(FG_SHADER_HEADERS "")
# fg_shader(<файл> <точка входа> <профиль>) → generated/shaders/<файл>_<вход>.h с массивом g_<файл>_<вход>
function(fg_shader file entry profile)
    get_filename_component(name ${file} NAME_WE)
    set(out ${FG_SHADER_OUT}/${name}_${entry}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${FG_SHADER_OUT}
        COMMAND ${FXC} /nologo /O3 /WX /T ${profile} /E ${entry} /Vn g_${name}_${entry} /Fh ${out}
                ${CMAKE_SOURCE_DIR}/shaders/${file}
        DEPENDS ${CMAKE_SOURCE_DIR}/shaders/${file}
        COMMENT "fxc ${file} (${entry}, ${profile})"
        VERBATIM)
    set(FG_SHADER_HEADERS ${FG_SHADER_HEADERS} ${out} PARENT_SCOPE)
endfunction()

fg_shader(Blend.hlsl VSMain vs_5_0)
fg_shader(Blend.hlsl PSMain ps_5_0)
fg_shader(DuplicateCheck.hlsl CSMain cs_5_0)
fg_shader(Pyramid.hlsl LumaCS cs_5_0)
fg_shader(Pyramid.hlsl DownCS cs_5_0)
fg_shader(FlowSearch.hlsl CSMain cs_5_0)
fg_shader(Interpolate.hlsl PSMain ps_5_0)
fg_shader(SceneCut.hlsl CountCS cs_5_0)
fg_shader(SceneCut.hlsl DecideCS cs_5_0)
fg_shader(HudMask.hlsl CSMain cs_5_0)

add_executable(ElmujaFGen WIN32 ${FG_SOURCES} ${FG_SHADER_HEADERS} res/app.manifest)
target_include_directories(ElmujaFGen PRIVATE src ${CMAKE_BINARY_DIR}/generated)
source_group("Shaders" FILES ${FG_SHADER_HEADERS})

target_compile_definitions(ElmujaFGen PRIVATE
    UNICODE _UNICODE            # Win32 API в UTF-16 (W-версии функций)
    NOMINMAX                    # без макросов min/max из windows.h
    WIN32_LEAN_AND_MEAN
    FG_VERSION="${PROJECT_VERSION}")

target_compile_options(ElmujaFGen PRIVATE
    /utf-8                      # исходники и строки в UTF-8 (русские комментарии и тексты)
    /W4 /permissive-
    /external:anglebrackets /external:W0   # не шумим предупреждениями из чужих заголовков
    /MP /Zi)

# PDB и в Release — пригодится для профилировщиков (PIX, Nsight)
target_link_options(ElmujaFGen PRIVATE /DEBUG /OPT:REF /OPT:ICF)

target_link_libraries(ElmujaFGen PRIVATE
    imgui::imgui
    nlohmann_json::nlohmann_json
    d3d11 dxgi dwmapi
    windowscodecs               # WIC: сохранение кадров в PNG (диагностика)
    windowsapp                  # C++/WinRT (Windows Graphics Capture)
    pdh                         # загрузка видеокарты по счётчикам Windows (панель)
    shell32 user32)

# Visual Studio: запускаемый проект по умолчанию
set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ElmujaFGen)
