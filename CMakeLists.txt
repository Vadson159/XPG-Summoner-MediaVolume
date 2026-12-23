cmake_minimum_required(VERSION 3.20)
project(SmartVolumeMixer VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Whole-program optimisation for the shipping build (/GL + /LTCG). Set before
# any target is created so both this exe and the imgui static lib pick it up -
# the payoff is cross-module inlining of the ImGui draw path and a noticeably
# smaller binary. Debug builds stay unaffected so they keep linking fast.
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)

if(MSVC)
    # /Gy + /OPT:REF,ICF: fold identical functions and drop unreferenced ones.
    # /Gw: the same for global data (ImGui and nlohmann_json carry plenty).
    # /Oi: intrinsics instead of calls for memcpy/strlen and friends.
    add_compile_options($<$<CONFIG:Release>:/Gy> $<$<CONFIG:Release>:/Gw> $<$<CONFIG:Release>:/Oi>)
    add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
endif()

include(FetchContent)

# nlohmann_json
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(nlohmann_json)

# imgui
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.90.4
)
FetchContent_MakeAvailable(imgui)

# Add ImGui as a library
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
# PUBLIC because an ImGui config define has to be identical in every
# translation unit that sees imgui.h, library and app alike. The metrics /
# debug-log / item-picker windows are dead weight in a shipping overlay.
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_DEBUG_TOOLS
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_OBSOLETE_KEYIO IMGUI_DISABLE_DEMO_WINDOWS)
# Only imgui_impl_win32.cpp reads this. Without it the backend LoadLibrary()s
# xinput1_4.dll (which drags SETUPAPI in with it) and polls a gamepad nothing
# here ever reads.
target_compile_definitions(imgui PRIVATE IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
# No d3dcompiler: src/ImGuiDx11Shaders.cpp answers the backend's D3DCompile()
# calls with precompiled bytecode, so d3dcompiler_47.dll is never loaded.
target_link_libraries(imgui PUBLIC d3d11 dwmapi)

add_executable(SmartVolumeMixer WIN32
    src/main.cpp
    src/OverlayWindow.cpp src/OverlayWindow.h
    src/PopupWindow.cpp src/PopupWindow.h
    src/ImGuiDx11Shaders.cpp
    src/AudioManager.cpp src/AudioManager.h
    src/AudioDevices.cpp src/AudioDevices.h
    src/DisplayControl.cpp src/DisplayControl.h
    src/AmdDdcSideChannel.cpp src/AmdDdcSideChannel.h src/AmdAdl.h
    src/QuickActions.cpp src/QuickActions.h
    src/InputHook.cpp src/InputHook.h src/MuteHdrHotkey.h src/HdrHotkey.h
    src/OnDemandThread.h
    src/Config.cpp src/Config.h
    src/Autostart.cpp src/Autostart.h
    src/UIManager.cpp src/UIManager.h
    src/PolicyConfig.h
    src/StrUtil.h
    src/Perf.h
    src/resources.rc
)

target_link_libraries(SmartVolumeMixer PRIVATE
    imgui
    nlohmann_json::nlohmann_json
    d3d11
    dwmapi
    ole32
    oleaut32
    psapi
    dxva2      # DDC/CI monitor configuration (SetVCPFeature)
    user32
    gdi32      # the popups' text (PopupWindow.cpp)
    windowsapp # C++/WinRT (SMTC); also pinned by a pragma in AudioManager.cpp
)

target_compile_definitions(SmartVolumeMixer PRIVATE UNICODE _UNICODE)

# Delay-loaded: d3d11.dll is only needed by the settings menu (the popups are
# plain GDI, see PopupWindow.h), so a session that never opens it never maps it -
# nor dxgi/dxcore and the driver stack behind it. Never FreeLibrary'd once loaded.
if(MSVC)
    target_link_options(SmartVolumeMixer PRIVATE "/DELAYLOAD:d3d11.dll")
    # Only the quick actions need these: dxva2 (DDC/CI monitor input),
    # SETUPAPI (the AMD side channel's driver-package lookup) and dwmapi
    # (skipping cloaked windows when moving them to the other monitor).
    target_link_options(SmartVolumeMixer PRIVATE
        "/DELAYLOAD:dxva2.dll" "/DELAYLOAD:setupapi.dll" "/DELAYLOAD:dwmapi.dll")
    target_link_libraries(SmartVolumeMixer PRIVATE delayimp)
endif()

# Measurement build for the optimization work (src/Perf.h, tools/perf/).
# Writes timings to perf.log next to the exe. Never ship with this on.
option(SVM_PERF "Build with the perf.log timing harness" OFF)
if(SVM_PERF)
    target_compile_definitions(SmartVolumeMixer PRIVATE SVM_PERF)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(MuteHdrHotkeyTests tests/MuteHdrHotkeyTests.cpp)
    target_include_directories(MuteHdrHotkeyTests PRIVATE src)
    add_test(NAME MuteHdrHotkeyTests COMMAND MuteHdrHotkeyTests)

    add_executable(OnDemandThreadTests tests/OnDemandThreadTests.cpp)
    target_include_directories(OnDemandThreadTests PRIVATE src)
    target_link_libraries(OnDemandThreadTests PRIVATE ole32)
    add_test(NAME OnDemandThreadTests COMMAND OnDemandThreadTests)

    add_executable(PopupWindowTests tests/PopupWindowTests.cpp src/PopupWindow.cpp)
    target_include_directories(PopupWindowTests PRIVATE src)
    target_compile_definitions(PopupWindowTests PRIVATE UNICODE _UNICODE)
    target_link_libraries(PopupWindowTests PRIVATE gdi32 user32)
    add_test(NAME PopupWindowTests COMMAND PopupWindowTests)

    add_executable(AudioManagerTests tests/AudioManagerTests.cpp src/AudioManager.cpp src/Config.cpp)
    target_include_directories(AudioManagerTests PRIVATE src)
    target_compile_definitions(AudioManagerTests PRIVATE UNICODE _UNICODE)
    target_link_libraries(AudioManagerTests PRIVATE nlohmann_json::nlohmann_json ole32 windowsapp)
    add_test(NAME AudioManagerTests COMMAND AudioManagerTests)
    set_tests_properties(AudioManagerTests PROPERTIES SKIP_RETURN_CODE 77) # no output device

    add_executable(AutostartTests tests/AutostartTests.cpp src/Autostart.cpp)
    target_include_directories(AutostartTests PRIVATE src)
    target_compile_definitions(AutostartTests PRIVATE UNICODE _UNICODE)
    target_link_libraries(AutostartTests PRIVATE advapi32)
    add_test(NAME AutostartTests COMMAND AutostartTests)
endif()
