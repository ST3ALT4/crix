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
else()
    message(STATUS "Using system imgui + vendored backends")
    find_library(IMGUI_SYSTEM_LIBRARY NAMES imgui REQUIRED)
    add_library(imgui STATIC
        src/visualizer/imgui/imgui_impl_sdl3.cpp
        src/visualizer/imgui/imgui_impl_vulkan.cpp
    )
    target_include_directories(imgui PUBLIC include/visualizer/imgui)
    target_link_libraries(imgui PUBLIC ${IMGUI_SYSTEM_LIBRARY} Vulkan::Vulkan)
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

target_link_libraries(imgui PUBLIC ${CRIX_SDL3_TARGET})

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

# ── Shader compilation ────────────────────────────────────────────────────────

find_program(SLANGC_EXECUTABLE NAMES slangc HINTS /opt/slang/bin)

set(CRIX_SHADER_NAMES canvas_bg node_sdf edge_sdf)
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
                DEPENDS "${SLANG_SRC}" "${CMAKE_SOURCE_DIR}/shaders/common.slang"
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

# ── Core library (shared by crix and crix-test) ───────────────────────────────

add_library(crix_core STATIC
    src/common/compiler_helper.cpp
    src/common/language.cpp
    src/common/subprocess.cpp
    src/common/temp_files.cpp
    src/common/trace_model.cpp
    src/common/value_utils.cpp
    src/static/lsp_client.cpp
    src/static/program_graph.cpp
    src/static/fact_extractor.cpp
    src/model/plan_features.cpp
    src/model/plan_model.cpp
    src/runtime/runtime_analyze.cpp
    src/runtime/complexity_estimator.cpp
    src/runtime/harness_generator.cpp
    src/runtime/trace_pipeline.cpp
    src/report/report.cpp
    src/visualizer/anim_engine.cpp
    src/visualizer/layout_builders.cpp
    src/visualizer/structure_graph.cpp
    src/visualizer/trace_visual_adapter.cpp
    src/server/engine.cpp
    src/server/server.cpp
)
target_include_directories(crix_core PUBLIC ${CMAKE_SOURCE_DIR}/include)

# ONNX Runtime runs the render-plan model (model/plan/). Required: CRIX has no
# rule-based fallback.
find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h PATH_SUFFIXES onnxruntime onnxruntime/core/session)
find_library(ONNXRUNTIME_LIBRARY onnxruntime)
if(NOT ONNXRUNTIME_INCLUDE_DIR OR NOT ONNXRUNTIME_LIBRARY)
    message(FATAL_ERROR "ONNX Runtime not found (onnxruntime_cxx_api.h / libonnxruntime): it runs the render-plan model")
endif()
message(STATUS "ONNX Runtime: ${ONNXRUNTIME_LIBRARY}")
target_include_directories(crix_core PUBLIC ${ONNXRUNTIME_INCLUDE_DIR})
target_link_libraries(crix_core PUBLIC ${ONNXRUNTIME_LIBRARY})
target_compile_options(crix_core PRIVATE -Wall -Wextra)
target_link_libraries(crix_core PUBLIC
    ${CRIX_CPPDAP_TARGET}
    ${CRIX_JSONCPP_TARGET}
    imgui
    Threads::Threads
)

# ── Main executable ───────────────────────────────────────────────────────────

add_executable(crix
    src/main.cpp
    src/visualizer/vk_context.cpp
    src/visualizer/vk_pipeline.cpp
    src/visualizer/scene_renderer.cpp
    src/visualizer/visualizer_app.cpp
    src/visualizer/ui_overlay.cpp
    src/visualizer/ui_overlay_viewer.cpp
    src/visualizer/viewer_inspector.cpp
    src/visualizer/viewer_media_dock.cpp
    src/visualizer/ui_overlay_file_dialog.cpp
    src/visualizer/ui_overlay_answer.cpp
)
add_dependencies(crix crix_shaders)
target_compile_options(crix PRIVATE -Wall -Wextra)
target_link_libraries(crix PRIVATE
    crix_core
    ${CRIX_SDL3_TARGET}
    imgui
    Vulkan::Vulkan
)

# ── Web page (ui/, built with Bun into ui/dist/index.html; crix --serve needs it) ──

find_program(BUN_EXECUTABLE bun)
if(BUN_EXECUTABLE)
    file(GLOB_RECURSE UI_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/ui/src/*")
    add_custom_command(
        OUTPUT "${CMAKE_SOURCE_DIR}/ui/dist/index.html"
        COMMAND "${BUN_EXECUTABLE}" install --frozen-lockfile --silent
        COMMAND "${BUN_EXECUTABLE}" build.ts
        DEPENDS ${UI_SOURCES} ui/build.ts ui/package.json ui/bun.lock
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/ui"
        COMMENT "Building the web page")
    add_custom_target(crix-ui ALL DEPENDS "${CMAKE_SOURCE_DIR}/ui/dist/index.html")
else()
    message(WARNING "bun not found: the web page (crix --serve) is not built")
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────

enable_testing()

add_executable(crix-test
    tests/test_runner.cpp
    tests/test_harness_gen.cpp
    tests/test_compiler_and_trace.cpp
    tests/test_anim_engine.cpp
    tests/test_fact_extractor.cpp
    tests/test_program_graph.cpp
    tests/test_plan_model.cpp
    tests/test_tracing.cpp
    tests/test_server.cpp
)
target_compile_definitions(crix-test PRIVATE CRIX_TEST_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
target_compile_options(crix-test PRIVATE -Wall -Wextra)
target_link_libraries(crix-test PRIVATE crix_core)

# Dev tool: dumps traces and the render-plan model's exact inputs for model/ scripts
add_executable(crix-features tools/crix_features.cpp)
target_compile_options(crix-features PRIVATE -Wall -Wextra)
target_link_libraries(crix-features PRIVATE crix_core)
add_test(NAME crix-test COMMAND crix-test)
if(BUN_EXECUTABLE)
    add_test(NAME ui-test COMMAND "${BUN_EXECUTABLE}" test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/ui")
endif()
