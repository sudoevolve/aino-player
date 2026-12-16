cmake_minimum_required(VERSION 3.22.1)
project(aino_core VERSION 0.5.7 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)

set(AINO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")

# ---- QuickJS (落雪音源脚本 & 内置平台适配器运行时) ----
add_library(quickjs STATIC
    "${AINO_ROOT}/vendor/quickjs/quickjs.c"
    "${AINO_ROOT}/vendor/quickjs/libregexp.c"
    "${AINO_ROOT}/vendor/quickjs/libunicode.c"
    "${AINO_ROOT}/vendor/quickjs/dtoa.c"
)
target_include_directories(quickjs PUBLIC "${AINO_ROOT}/vendor/quickjs")
target_compile_definitions(quickjs PRIVATE _GNU_SOURCE)
target_compile_options(quickjs PRIVATE -w)

# ---- 嵌入默认 providers/*.js 到 generated/aino_platforms.hpp ----
file(GLOB platform_scripts CONFIGURE_DEPENDS "${AINO_ROOT}/providers/*.js")
set(platform_header "#pragma once\n#include <utility>\nnamespace prov { inline const std::pair<const char*, const char*> bundled_scripts[] = {\n")
foreach(script IN LISTS platform_scripts)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${script}")
    get_filename_component(script_name "${script}" NAME)
    file(READ "${script}" script_code)
    string(APPEND platform_header "{\"${script_name}\", R\"AINOPLATFORM(${script_code})AINOPLATFORM\"},\n")
endforeach()
string(APPEND platform_header "}; }\n")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/generated/aino_platforms.hpp" CONTENT "${platform_header}")

add_library(aino_core SHARED android_bridge.cpp)
target_include_directories(aino_core PRIVATE
    "${AINO_ROOT}/src"
    "${AINO_ROOT}/vendor/quickjs"
    "${CMAKE_BINARY_DIR}/generated"
)
target_compile_definitions(aino_core PRIVATE
    AINO_PLAYER_VERSION="${PROJECT_VERSION}"
    AINO_PLAYER_RELEASE_VERSION="${PROJECT_VERSION}"
)
target_compile_options(aino_core PRIVATE -Wall -Wextra -Wno-deprecated-declarations)
find_library(log-lib log)
target_link_libraries(aino_core PRIVATE quickjs ${log-lib})
