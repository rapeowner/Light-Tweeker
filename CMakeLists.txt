cmake_minimum_required(VERSION 3.24)
project(FramePilot LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "FramePilot requires 64-bit Windows.")
endif()

set(NVAPI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/nvapi" CACHE PATH "Path to the NVIDIA NVAPI SDK")
add_executable(FramePilot WIN32 main.cpp motion.hpp interface.inl workspace.inl profiles.inl dialogs.inl engine.cpp tweaks.cpp games.cpp app.rc)
target_compile_features(FramePilot PRIVATE cxx_std_20)
target_compile_definitions(FramePilot PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(FramePilot PRIVATE /W4 /utf-8 /permissive-)
target_link_options(FramePilot PRIVATE /MANIFEST:NO)
set_property(TARGET FramePilot PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_property(TARGET FramePilot PROPERTY OUTPUT_NAME LightTweeker)
target_include_directories(FramePilot PRIVATE "${NVAPI_DIR}")
target_link_libraries(FramePilot PRIVATE
  advapi32 comctl32 comdlg32 dxgi dwmapi ole32 powrprof pdh psapi
  shell32 shlwapi user32 gdi32 gdiplus winmm uuid
  "${NVAPI_DIR}/amd64/nvapi64.lib")
