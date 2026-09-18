cmake_minimum_required(VERSION 3.16)

set(APP_NAME SHam)
project(${APP_NAME} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- external/spdlog ---
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
add_subdirectory(external/spdlog)

# --- external/nlohmann_json ---
add_subdirectory(external/json)

# --- external/cpp-httplib ---
# Отключаем лишнее. Если нужен HTTPS — включите HTTPLIB_REQUIRE_OPENSSL.
# set(HTTPLIB_REQUIRE_OPENSSL OFF CACHE BOOL "" FORCE)
# set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
add_subdirectory(external/cpp-httplib)

# --- наш проект ---
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/*.h"
    "${CMAKE_SOURCE_DIR}/src/*.hpp"
)

add_executable(${APP_NAME} ${SOURCES})

target_include_directories(${APP_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")

target_compile_definitions(${APP_NAME} PRIVATE
    CPPHTTPLIB_WEBSOCKET_SUPPORT
)

target_link_libraries(${APP_NAME} PRIVATE
    spdlog::spdlog
    nlohmann_json::nlohmann_json
    httplib::httplib
)

set_target_properties(${APP_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}"
)