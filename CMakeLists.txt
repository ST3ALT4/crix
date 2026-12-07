cmake_minimum_required(VERSION 3.20)
project(crix LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)

# ── External dependencies (prefer external/ submodules, fall back to system) ──

# 1. ImGui
if(EXISTS "${CMAKE_SOURCE_DIR}/external/imgui/imgui.h")
    message(STATUS "Using external/imgui submodule")
    add_library(imgui STATIC
        external/imgui/imgui.cpp
        external/imgui/imgui_draw.cpp
        external/imgui/imgui_tables.cpp
        external/imgui/imgui_widgets.cpp
        external/imgui/imgui_demo.cpp
        external/imgui/backends/imgui_impl_sdl3.cpp
        external/imgui/backends/imgui_impl_vulkan.cpp
    )
    target_include_directories(imgui PUBLIC
        external/imgui
        external/imgui/backends
    )
    target_link_libraries(imgui PUBLIC Vulkan::Vulkan)
    set(CRIX_IMGUI_TARGET imgui)
    set(CRIX_USE_VENDORED_IMGUI_BACKENDS OFF)
else()
    message(STATUS "Using system imgui + vendored backends")
    set(CRIX_IMGUI_TARGET imgui)
    set(CRIX_USE_VENDORED_IMGUI_BACKENDS ON)
endif()

# 2. SDL3
if(EXISTS "${CMAKE_SOURCE_DIR}/external/SDL/CMakeLists.txt")
    message(STATUS "Using external/SDL submodule")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    add_subdirectory(external/SDL)
    set(CRIX_SDL3_TARGET SDL3::SDL3)
else()
    find_package(SDL3 QUIET)
    if(SDL3_FOUND)
        set(CRIX_SDL3_TARGET SDL3::SDL3)
    else()
        pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
        set(CRIX_SDL3_TARGET PkgConfig::SDL3)
    endif()
endif()

if(TARGET imgui AND NOT CRIX_USE_VENDORED_IMGUI_BACKENDS)
    target_link_libraries(imgui PUBLIC ${CRIX_SDL3_TARGET})
endif()

# 3. cppdap
if(EXISTS "${CMAKE_SOURCE_DIR}/external/cppdap/CMakeLists.txt")
    message(STATUS "Using external/cppdap submodule")
    add_subdirectory(external/cppdap)
    set(CRIX_CPPDAP_TARGET cppdap)
else()
    find_package(cppdap QUIET)
    if(TARGET cppdap::cppdap)
        set(CRIX_CPPDAP_TARGET cppdap::cppdap)
    elseif(TARGET cppdap)
        set(CRIX_CPPDAP_TARGET cppdap)
    else()
        set(CRIX_CPPDAP_TARGET cppdap)
    endif()
endif()

# 4. jsoncpp
if(EXISTS "${CMAKE_SOURCE_DIR}/external/jsoncpp/CMakeLists.txt")
    message(STATUS "Using external/jsoncpp submodule")
    set(JSONCPP_WITH_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(external/jsoncpp)
    if(TARGET jsoncpp_static)
        set(CRIX_JSONCPP_TARGET jsoncpp_static)
    else()
        set(CRIX_JSONCPP_TARGET jsoncpp_lib)
    endif()
else()
    pkg_check_modules(JSONCPP QUIET IMPORTED_TARGET jsoncpp)
    if(JSONCPP_FOUND)
        set(CRIX_JSONCPP_TARGET PkgConfig::JSONCPP)
    else()
        set(CRIX_JSONCPP_TARGET jsoncpp)
    endif()
endif()

# ── System / Toolchain dependencies ───────────────────────────────────────────

# libdw / libelf
pkg_check_modules(LIBDW QUIET IMPORTED_TARGET libdw)
if(LIBDW_FOUND)
    set(CRIX_LIBDW_TARGET PkgConfig::LIBDW)
else()
    set(CRIX_LIBDW_TARGET dw elf)
endif()

# LLVM flags (matching Makefile: strip -fno-exceptions)
find_program(LLVM_CONFIG_EXECUTABLE NAMES llvm-config)
set(CRIX_LLVM_CXXFLAGS "")
set(CRIX_LLVM_LDFLAGS "")
if(LLVM_CONFIG_EXECUTABLE)
    execute_process(
        COMMAND ${LLVM_CONFIG_EXECUTABLE} --cxxflags
        OUTPUT_VARIABLE _llvm_cxxflags
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    string(REPLACE "-fno-exceptions" "" _llvm_cxxflags "${_llvm_cxxflags}")
    separate_arguments(CRIX_LLVM_CXXFLAGS UNIX_COMMAND "${_llvm_cxxflags}")

    execute_process(
        COMMAND ${LLVM_CONFIG_EXECUTABLE} --ldflags
        OUTPUT_VARIABLE _llvm_ldflags
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    separate_arguments(CRIX_LLVM_LDFLAGS UNIX_COMMAND "${_llvm_ldflags}")
endif()

# ── Shader compilation ────────────────────────────────────────────────────────

find_program(SLANGC_EXECUTABLE NAMES slangc HINTS /opt/slang/bin)

set(CRIX_SHADER_NAMES bar_visualizer canvas_bg node_sdf edge_sdf)
set(CRIX_SHADER_OUTPUTS "")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/shaders")

foreach(SHADER_NAME IN LISTS CRIX_SHADER_NAMES)
    set(SLANG_SRC "${CMAKE_SOURCE_DIR}/shaders/${SHADER_NAME}.slang")
    foreach(STAGE IN ITEMS vertex fragment)
        if(STAGE STREQUAL "vertex")
            set(EXT "vert")
            set(ENTRY "vertexMain")
        else()
            set(EXT "frag")
            set(ENTRY "fragmentMain")
        endif()

        set(SPV_OUT "${CMAKE_BINARY_DIR}/shaders/${SHADER_NAME}.${EXT}.spv")
        set(SPV_PREBUILT "${CMAKE_SOURCE_DIR}/shaders/${SHADER_NAME}.${EXT}.spv")

        if(SLANGC_EXECUTABLE)
            add_custom_command(
                OUTPUT "${SPV_OUT}"
                COMMAND "${SLANGC_EXECUTABLE}" "${SLANG_SRC}" -target spirv -entry "${ENTRY}" -stage "${STAGE}" -o "${SPV_OUT}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SPV_OUT}" "${SPV_PREBUILT}"
                DEPENDS "${SLANG_SRC}"
                COMMENT "Compiling Slang shader ${SHADER_NAME}.${EXT}.spv"
                VERBATIM
            )
        elseif(EXISTS "${SPV_PREBUILT}")
            add_custom_command(
                OUTPUT "${SPV_OUT}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SPV_PREBUILT}" "${SPV_OUT}"
                DEPENDS "${SPV_PREBUILT}"
                COMMENT "Copying precompiled shader ${SHADER_NAME}.${EXT}.spv"
                VERBATIM
            )
        else()
            message(FATAL_ERROR "slangc not found and no precompiled shader at ${SPV_PREBUILT}")
        endif()

        list(APPEND CRIX_SHADER_OUTPUTS "${SPV_OUT}")
    endforeach()
endforeach()

add_custom_target(crix_shaders ALL DEPENDS ${CRIX_SHADER_OUTPUTS})

# ── Main executable ───────────────────────────────────────────────────────────

set(CRIX_SOURCES
    src/main.cpp
    src/common/compiler_helper.cpp
    src/common/trace_model.cpp
    src/common/value_utils.cpp
    src/common/track_spec.cpp
    src/common/graph_snapshot.cpp
    src/static/lsp_analyzer.cpp
    src/static/lsif_analyzer.cpp
    src/runtime/runtime_analyze.cpp
    src/runtime/graph_snapshotter.cpp
    src/runtime/complexity_estimator.cpp
    src/runtime/topology_detector.cpp
    src/runtime/behavior_analyzer.cpp
    src/runtime/topology_inferrer.cpp
    src/runtime/harness_generator.cpp
    src/report/report.cpp
    src/visualizer/anim_engine.cpp
    src/visualizer/layout_builders.cpp
    src/visualizer/trace_visual_adapter.cpp
    src/visualizer/vk_context.cpp
    src/visualizer/vk_pipeline.cpp
    src/visualizer/scene_renderer.cpp
    src/visualizer/visualizer_app.cpp
    src/visualizer/ui_overlay.cpp
    src/visualizer/ui_overlay_explorer.cpp
    src/visualizer/explorer_inspector.cpp
    src/visualizer/explorer_media_dock.cpp
    src/visualizer/ui_overlay_file_dialog.cpp
    src/visualizer/ui_overlay_arena.cpp
)

if(CRIX_USE_VENDORED_IMGUI_BACKENDS)
    list(APPEND CRIX_SOURCES
        src/visualizer/imgui/imgui_impl_sdl3.cpp
        src/visualizer/imgui/imgui_impl_vulkan.cpp
    )
endif()

add_executable(crix ${CRIX_SOURCES})
add_dependencies(crix crix_shaders)

target_include_directories(crix PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/common
    ${CMAKE_SOURCE_DIR}/include/static
    ${CMAKE_SOURCE_DIR}/include/runtime
    ${CMAKE_SOURCE_DIR}/include/visualizer
    ${CMAKE_SOURCE_DIR}/include/visualizer/imgui
    ${CMAKE_SOURCE_DIR}/include/report
)

target_compile_options(crix PRIVATE
    -Wall
    -Wextra
    -fexceptions
    ${CRIX_LLVM_CXXFLAGS}
)

target_link_options(crix PRIVATE ${CRIX_LLVM_LDFLAGS})

target_link_libraries(crix PRIVATE
    ${CRIX_LIBDW_TARGET}
    ${CRIX_CPPDAP_TARGET}
    ${CRIX_JSONCPP_TARGET}
    ${CRIX_SDL3_TARGET}
    ${CRIX_IMGUI_TARGET}
    Vulkan::Vulkan
    Threads::Threads
)

# ── Tests ─────────────────────────────────────────────────────────────────────

enable_testing()

add_executable(crix-test
    src/runtime/harness_generator.cpp
    src/runtime/topology_inferrer.cpp
    src/runtime/topology_detector.cpp
    src/runtime/behavior_analyzer.cpp
    src/common/compiler_helper.cpp
    src/common/trace_model.cpp
    src/common/value_utils.cpp
    src/common/graph_snapshot.cpp
    src/runtime/complexity_estimator.cpp
    src/visualizer/anim_engine.cpp
    src/visualizer/layout_builders.cpp
    src/visualizer/trace_visual_adapter.cpp
    tests/test_runner.cpp
    tests/test_harness_gen.cpp
    tests/test_topology_inferrer.cpp
    tests/test_compiler_and_trace.cpp
    tests/test_anim_engine.cpp
)
target_include_directories(crix-test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/include/common
    ${CMAKE_SOURCE_DIR}/include/runtime
    ${CMAKE_SOURCE_DIR}/include/visualizer
    ${JSONCPP_INCLUDE_DIRS}
)
target_link_libraries(crix-test PRIVATE
    ${JSONCPP_LIBRARIES}
    ${CRIX_IMGUI_TARGET}
    Vulkan::Vulkan
)
add_test(NAME crix-test COMMAND crix-test)
