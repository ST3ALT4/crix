# The libraries CRIX links: the system's if they are installed, else downloaded into the build
# folder, each with a fixed version and checksum. Sets CRIX_LIBRARIES (targets to link).
option(CRIX_SYSTEM_LIBS "Use the system's cppdap, jsoncpp and ONNX Runtime where they are installed" ON)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)   # a new version of a download is noticed by its files' dates
endif()

# 1. cppdap
if(CRIX_SYSTEM_LIBS)
    find_package(cppdap QUIET)
    pkg_check_modules(JSONCPP QUIET IMPORTED_TARGET jsoncpp)
endif()

# 2. jsoncpp. A downloaded cppdap is built with it too, from its sources.
if(TARGET cppdap::cppdap AND TARGET PkgConfig::JSONCPP)
    message(STATUS "jsoncpp: the system's")
    set(crix_jsoncpp PkgConfig::JSONCPP)
else()
    message(STATUS "jsoncpp: downloaded")
    foreach(off JSONCPP_WITH_TESTS JSONCPP_WITH_POST_BUILD_UNITTEST BUILD_SHARED_LIBS BUILD_OBJECT_LIBS)
        set(${off} OFF CACHE BOOL "" FORCE)
    endforeach()
    FetchContent_Declare(jsoncpp
        URL https://github.com/open-source-parsers/jsoncpp/archive/refs/tags/1.9.6.tar.gz
        URL_HASH SHA256=f93b6dd7ce796b13d02c108bc9f79812245a82e577581c4c9aabe57075c90ea2)
    FetchContent_MakeAvailable(jsoncpp)
    set(crix_jsoncpp jsoncpp_static)
endif()

if(TARGET cppdap::cppdap)
    message(STATUS "cppdap: the system's")
    list(APPEND CRIX_LIBRARIES cppdap::cppdap)
else()
    message(STATUS "cppdap: downloaded")
    set(CPPDAP_JSON_DIR "${jsoncpp_SOURCE_DIR}")
    FetchContent_Declare(cppdap
        URL https://github.com/google/cppdap/archive/refs/tags/dap-1.58.0-a.tar.gz
        URL_HASH SHA256=5d35ca5db78570b6bef698e3365f79bd82a4f78e8393546387f78d7bdb2a2a08)
    FetchContent_MakeAvailable(cppdap)
    target_compile_options(cppdap PRIVATE -include cstdint -w)   # it forgets this header, which newer GCCs need
    list(APPEND CRIX_LIBRARIES cppdap)
endif()
list(APPEND CRIX_LIBRARIES ${crix_jsoncpp})   # after cppdap, which needs it

# 3. ONNX Runtime runs the render-plan model. Required: CRIX has no rule-based fallback.
if(CRIX_SYSTEM_LIBS)
    find_path(ONNXRUNTIME_INCLUDE_DIR onnxruntime_cxx_api.h PATH_SUFFIXES onnxruntime onnxruntime/core/session)
    find_library(ONNXRUNTIME_LIBRARY onnxruntime)
else()   # what an earlier run found
    unset(ONNXRUNTIME_INCLUDE_DIR CACHE)
    unset(ONNXRUNTIME_LIBRARY CACHE)
endif()
add_library(crix_onnxruntime INTERFACE)
if(ONNXRUNTIME_INCLUDE_DIR AND ONNXRUNTIME_LIBRARY)
    message(STATUS "ONNX Runtime: ${ONNXRUNTIME_LIBRARY}")
    target_include_directories(crix_onnxruntime INTERFACE "${ONNXRUNTIME_INCLUDE_DIR}")
    target_link_libraries(crix_onnxruntime INTERFACE "${ONNXRUNTIME_LIBRARY}")
else()
    set(onnx_version 1.22.0)
    set(onnx_file "libonnxruntime.so.1")   # the name crix looks for when it starts
    if(APPLE)
        set(onnx_file "libonnxruntime.${onnx_version}.dylib")
        if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
            set(onnx_system osx-arm64)
            set(onnx_hash cab6dcbd77e7ec775390e7b73a8939d45fec3379b017c7cb74f5b204c1a1cc07)
        else()
            set(onnx_system osx-x86_64)
            set(onnx_hash e4ec94a7696de74fb1b12846569aa94e499958af6ffa186022cfde16c9d617f0)
        endif()
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
        set(onnx_system linux-x64)
        set(onnx_hash 8344d55f93d5bc5021ce342db50f62079daf39aaafb5d311a451846228be49b3)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        set(onnx_system linux-aarch64)
        set(onnx_hash bb76395092d150b52c7092dc6b8f2fe4d80f0f3bf0416d2f269193e347e24702)
    else()
        message(FATAL_ERROR "ONNX Runtime has no download for ${CMAKE_SYSTEM_PROCESSOR}: install it")
    endif()
    message(STATUS "ONNX Runtime: downloaded")
    FetchContent_Declare(onnxruntime
        URL "https://github.com/microsoft/onnxruntime/releases/download/v${onnx_version}/onnxruntime-${onnx_system}-${onnx_version}.tgz"
        URL_HASH SHA256=${onnx_hash})
    FetchContent_MakeAvailable(onnxruntime)
    target_include_directories(crix_onnxruntime INTERFACE "${onnxruntime_SOURCE_DIR}/include")
    target_link_libraries(crix_onnxruntime INTERFACE "${onnxruntime_SOURCE_DIR}/lib/${onnx_file}")
    file(REAL_PATH "${onnxruntime_SOURCE_DIR}/lib/${onnx_file}" onnx_real)
    install(FILES "${onnx_real}" DESTINATION lib RENAME "${onnx_file}" COMPONENT crix)
endif()
list(APPEND CRIX_LIBRARIES crix_onnxruntime)
