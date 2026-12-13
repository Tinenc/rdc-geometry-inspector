cmake_minimum_required(VERSION 3.20)
project(RdcGeometryInspector VERSION 1.1.0 LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "RDC Geometry Inspector requires 64-bit Windows; use the x64 toolchain.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# One EXE plus one DLL per functional module. Build products stay in build/app/<Config>.
set(run_dir "${CMAKE_BINARY_DIR}/app/$<CONFIG>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${run_dir}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${run_dir}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>")
set(imgui "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui-1.91.9b")
set(rdapi "${CMAKE_CURRENT_SOURCE_DIR}/third_party/renderdoc-1.47-api")

set(tinecma_api "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinecmatool-1.46-api")

# Optional renderdoc.dll copy for standalone standard RenderDoc replay fallback.
set(renderdoc_dll "" CACHE FILEPATH "Path to RenderDoc renderdoc.dll")
if(NOT renderdoc_dll)
    foreach(candidate
            "I:/Works/GameReverse/GoW/Tools/RenderDoc_1.47_GoWEDay/renderdoc.dll"
            "C:/Program Files/RenderDoc/renderdoc.dll")
        if(EXISTS "${candidate}")
            set(renderdoc_dll "${candidate}" CACHE FILEPATH "" FORCE)
            break()
        endif()
    endforeach()
endif()
if(NOT renderdoc_dll OR NOT EXISTS "${renderdoc_dll}")
    message(STATUS "renderdoc.dll not found at build time; runtime will locate RenderDoc or TinecmaTool")
endif()

add_library(common_headers INTERFACE)
target_include_directories(common_headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/cpp")
target_compile_definitions(common_headers INTERFACE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS RENDERDOC_PLATFORM_WIN32)
if(MSVC)
    target_compile_options(common_headers INTERFACE /utf-8 /W3 /EHsc)
endif()

function(rdc_module name)
    add_library(${name} SHARED ${ARGN})
    target_link_libraries(${name} PRIVATE common_headers bcrypt shlwapi rpcrt4 ole32)
    target_compile_definitions(${name} PRIVATE RDC_EXPORT)
    set_target_properties(${name} PROPERTIES PREFIX "" OUTPUT_NAME "${name}")
endfunction()

rdc_module(common modules/common/common.cpp)
target_link_libraries(common PRIVATE windowscodecs)

rdc_module(replay modules/replay/replay.cpp)

add_executable(RdcReplayWorker modules/replay/replay_worker.cpp)
target_link_libraries(RdcReplayWorker PRIVATE common_headers bcrypt shlwapi rpcrt4 ole32)
target_include_directories(RdcReplayWorker PRIVATE "${rdapi}")

add_executable(RdcTinecmaWorker modules/replay/replay_worker.cpp)
target_link_libraries(RdcTinecmaWorker PRIVATE common_headers bcrypt shlwapi rpcrt4 ole32)
target_include_directories(RdcTinecmaWorker PRIVATE "${tinecma_api}")

rdc_module(importer modules/importer/importer.cpp)
# Cache compatibility is a producer version, not a checklist of optional files.
# Stable across rebuilds of identical sources; works from a Git-free source archive.
set(producer_signature "")
foreach(src modules/importer/importer.cpp modules/replay/replay.cpp modules/replay/replay_worker.cpp modules/replay/replay_dynlink.hpp modules/replay/d3d12_depth_scene.hpp cpp/camera_solve.hpp modules/link/link.cpp modules/common/common.cpp modules/scene/pipeline.hpp cpp/capture_layout.hpp cpp/capture_decode.hpp cpp/capture_view.hpp modules/replay/main_camera_draws.hpp cpp/main_draw.hpp modules/replay/visibility_events.hpp cpp/event_provenance.hpp)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${src}")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${src}" content)
    string(REPLACE "\r\n" "\n" content "${content}")
    string(SHA256 hash "${content}")
    string(APPEND producer_signature "${hash}")
endforeach()
string(SHA256 stamp "${producer_signature}")
string(SUBSTRING "${stamp}" 0 16 stamp)
target_compile_definitions(importer PRIVATE RDC_CACHE_VERSION="${PROJECT_VERSION}-${stamp}")
rdc_module(assets modules/assets/assets.cpp)
rdc_module(link modules/link/link.cpp)

add_library(imgui STATIC
    ${imgui}/imgui.cpp ${imgui}/imgui_draw.cpp ${imgui}/imgui_tables.cpp ${imgui}/imgui_widgets.cpp
    ${imgui}/backends/imgui_impl_win32.cpp ${imgui}/backends/imgui_impl_dx12.cpp)
target_include_directories(imgui PUBLIC "${imgui}" "${imgui}/backends")
target_compile_definitions(imgui PRIVATE UNICODE _UNICODE NOMINMAX)
rdc_module(scene modules/scene/scene_main.cpp modules/scene/pipeline.hpp modules/scene/picker.hpp src/main.cpp src/geometry.hpp src/selection3d.hpp src/orbit_axes.hpp)
target_link_libraries(scene PRIVATE imgui d3d12 dxgi dxguid d3dcompiler dwmapi shell32 comdlg32 ole32)
target_include_directories(scene PRIVATE "${imgui}" "${imgui}/backends" "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/modules/scene")

add_executable(RdcInspector WIN32 modules/app/app.cpp)
add_dependencies(RdcInspector common replay RdcReplayWorker RdcTinecmaWorker importer assets link scene runtime_files_stage)
target_link_libraries(RdcInspector PRIVATE common_headers comctl32 shell32 ole32 shlwapi gdi32 user32)
target_compile_definitions(RdcInspector PRIVATE RDC_APP)

# Shaders and docs are runtime data, resolved relative to the EXE.
set(runtime_files shaders/scene-rgb.hlsl docs/USER_GUIDE.zh-CN.md)
list(TRANSFORM runtime_files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
add_custom_target(runtime_files_stage ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${run_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${runtime_files} "${run_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${imgui}/LICENSE.txt" "${run_dir}/ImGui-LICENSE.txt"
    VERBATIM)
if(renderdoc_dll)
    add_custom_command(TARGET runtime_files_stage POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${renderdoc_dll}" "${run_dir}/renderdoc.dll" VERBATIM)
    install(FILES "${renderdoc_dll}" DESTINATION . RENAME renderdoc.dll)
endif()

install(TARGETS RdcInspector RdcReplayWorker RdcTinecmaWorker common replay importer assets link scene RUNTIME DESTINATION . LIBRARY DESTINATION .)
install(FILES ${runtime_files} DESTINATION .)
install(FILES "${imgui}/LICENSE.txt" DESTINATION . RENAME ImGui-LICENSE.txt)

option(BUILD_TESTING "Build the C++ synthetic tests" OFF)
include(CTest)
if(BUILD_TESTING)
    add_executable(rdc_tests tests/rdc_tests.cpp)
    target_link_libraries(rdc_tests PRIVATE common_headers bcrypt rpcrt4)
    add_test(NAME rdc_tests COMMAND rdc_tests)
endif()
