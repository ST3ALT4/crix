cmake_minimum_required(VERSION 3.20)
project(crix VERSION 0.1.0 LANGUAGES CXX)   # editors/vscode/package.json has the same

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

# ── External dependencies (from external/ if they are there, else the system's) ──

# 1. cppdap
if(EXISTS "${CMAKE_SOURCE_DIR}/external/cppdap/CMakeLists.txt")
    message(STATUS "Using external/cppdap")
    add_subdirectory(external/cppdap)
    set(CRIX_CPPDAP_TARGET cppdap)
else()
    find_package(cppdap QUIET)
    if(TARGET cppdap::cppdap)
        set(CRIX_CPPDAP_TARGET cppdap::cppdap)
    elseif(TARGET cppdap)
        set(CRIX_CPPDAP_TARGET cppdap)
    else()
        message(FATAL_ERROR "cppdap not found: install it, or see external/README.md")
    endif()
endif()

# 2. jsoncpp
if(EXISTS "${CMAKE_SOURCE_DIR}/external/jsoncpp/CMakeLists.txt")
    message(STATUS "Using external/jsoncpp")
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
        message(FATAL_ERROR "jsoncpp not found: install it, or see external/README.md")
    endif()
endif()

enable_testing()

# ── Core library (shared by crix and crix-test) ───────────────────────────────

add_library(crix_core STATIC
    src/check/checker.cpp
    src/check/patterns.cpp
    src/check/function_inputs.cpp
    src/check/stdin_inputs.cpp
    src/common/compiler_helper.cpp
    src/common/doctor.cpp
    src/common/language.cpp
    src/common/sandbox.cpp
    src/common/subprocess.cpp
    src/common/temp_files.cpp
    src/common/display_text.cpp
    src/common/trace_model.cpp
    src/common/value_utils.cpp
    src/static/lsp_client.cpp
    src/static/program_graph.cpp
    src/static/fact_extractor.cpp
    src/model/plan_features.cpp
    src/model/plan_model.cpp
    src/runtime/dap_types.cpp
    src/runtime/debug_adapter.cpp
    src/runtime/debug_session.cpp
    src/runtime/live_locals.cpp
    src/runtime/mid_run_edit.cpp
    src/runtime/pipe_stream.cpp
    src/runtime/runtime_analyze.cpp
    src/runtime/rust_values.cpp
    src/runtime/value_reader.cpp
    src/runtime/harness_code.cpp
    src/runtime/harness_emit.cpp
    src/runtime/answer_lines.cpp
    src/runtime/harness_generator.cpp
    src/runtime/trace_pipeline.cpp
    src/visualizer/structure_graph.cpp
    src/visualizer/trace_visual_adapter.cpp
    src/server/engine.cpp
    src/server/server.cpp
)
target_compile_definitions(crix_core PUBLIC CRIX_VERSION="${PROJECT_VERSION}")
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
    Threads::Threads
)

# ── Main executable ───────────────────────────────────────────────────────────

add_executable(crix src/main.cpp)
target_compile_options(crix PRIVATE -Wall -Wextra)
target_link_libraries(crix PRIVATE crix_core)

# ── Web page (ui/, built with Bun into ui/dist/index.html; crix needs it to show anything) ──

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
    message(WARNING "bun not found: the web page is not built, only --stdio works")
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────

add_executable(crix-test
    tests/test_runner.cpp
    tests/test_harness_gen.cpp
    tests/test_compiler_and_trace.cpp
    tests/test_visual_scene.cpp
    tests/test_fact_extractor.cpp
    tests/test_program_graph.cpp
    tests/test_plan_model.cpp
    tests/test_tracing.cpp
    tests/test_server.cpp
    tests/test_common.cpp
    tests/test_structure_graph.cpp
    tests/test_app.cpp
    tests/test_answers.cpp
    tests/test_check.cpp
)
target_compile_definitions(crix-test PRIVATE CRIX_TEST_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
target_compile_options(crix-test PRIVATE -Wall -Wextra -UNDEBUG)   # the tests use assert()
target_link_libraries(crix-test PRIVATE crix_core)
add_dependencies(crix-test crix)   # the app tests run it

# Dev tool: dumps traces and the render-plan model's exact inputs for model/ scripts
option(CRIX_MODEL_TOOLS "Build crix-features, which the scripts in model/ need" OFF)
if(CRIX_MODEL_TOOLS)
    add_executable(crix-features tools/crix_features.cpp)
    target_compile_options(crix-features PRIVATE -Wall -Wextra)
    target_link_libraries(crix-features PRIVATE crix_core)
endif()

# One test per suite, for "ctest -j".
foreach(suite common harness_gen compiler_and_trace visual_scene fact_extractor program_graph plan_model tracing
              structure_graph server app answers check)
    add_test(NAME ${suite} COMMAND crix-test --filter=${suite} WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endforeach()
find_program(NVIM_EXECUTABLE nvim)
find_program(LLDB_DAP_EXECUTABLE lldb-dap)
if(NVIM_EXECUTABLE AND LLDB_DAP_EXECUTABLE)
    add_test(NAME nvim-plugin COMMAND "${NVIM_EXECUTABLE}" --headless -u NONE -l "${CMAKE_SOURCE_DIR}/editors/nvim/test/run.lua" $<TARGET_FILE:crix>
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
if(BUN_EXECUTABLE)
    add_test(NAME vscode-extension COMMAND "${BUN_EXECUTABLE}" test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/editors/vscode")
    add_test(NAME ui-test COMMAND "${BUN_EXECUTABLE}" test WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/ui")
endif()

# ── Package (scripts/package.sh) ──────────────────────────────────────────────

if(APPLE)
    set_target_properties(crix PROPERTIES INSTALL_RPATH "@loader_path/../lib")
else()
    set_target_properties(crix PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
endif()
install(TARGETS crix RUNTIME DESTINATION bin COMPONENT crix)
install(FILES models/plan/plan.json models/plan/function.onnx DESTINATION models/plan COMPONENT crix)
install(FILES ui/dist/index.html DESTINATION ui/dist COMPONENT crix OPTIONAL)
