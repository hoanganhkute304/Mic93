cmake_minimum_required(VERSION 3.16)
project(MicEffectsStudio LANGUAGES CXX)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 1. Khai báo danh sách các file ImGui
set(IMGUI_SOURCES
    src/imgui/imgui.cpp
    src/imgui/imgui_draw.cpp
    src/imgui/imgui_tables.cpp
    src/imgui/imgui_widgets.cpp
    src/imgui/imgui_impl_win32.cpp
    src/imgui/imgui_impl_dx11.cpp
    src/app.rc
)

# 2. Tạo file chạy chính (Thêm WIN32 để ẩn cửa sổ Console đen)
add_executable(MicEffectsStudio WIN32
    src/main.cpp
    src/WebAccountBridge.cpp
    src/AudioEngine.cpp
    src/PianoSampler.cpp
    src/PianoPerformance.cpp
    src/PianoEop.cpp
    ${IMGUI_SOURCES}
)

# 3. Nạp đường dẫn thư viện
add_executable(Mic93DriverSetup WIN32 src/DriverSetup.cpp)
target_link_libraries(Mic93DriverSetup PRIVATE ole32 setupapi uuid)

target_include_directories(MicEffectsStudio PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/libs
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

set(MIC93_FIREBASE_KEY "" CACHE STRING "Optional Firebase client API key")
target_compile_definitions(MicEffectsStudio PRIVATE MIC93_FIREBASE_KEY="${MIC93_FIREBASE_KEY}")

# 4. Bắt buộc: Link toàn bộ thư viện đồ họa DirectX 11, GDI+ và âm thanh Win32
target_link_libraries(MicEffectsStudio PRIVATE
    d3d11 
    d3dcompiler 
    dxgi 
    comctl32 
    Comdlg32 
    Shell32 
    gdiplus 
    urlmon
    winmm
    ole32
    user32
    gdi32
    ws2_32
    winhttp
    bcrypt
)

# 5. Tùy chọn Compile
if(MSVC)    
    target_compile_options(MicEffectsStudio PRIVATE /W4 /EHsc /utf-8)
else()    
    target_compile_options(MicEffectsStudio PRIVATE -Wall -Wextra -Wpedantic)
endif()
