cmake_minimum_required(VERSION 3.16)

set(APP_NAME SmartHam)
project(${APP_NAME} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Собираем все .cpp и заголовки из src/ рекурсивно.
# CONFIGURE_DEPENDS — CMake сам пересканирует папку при сборке,
# если что-то добавил/удалил, без ручного перезапуска конфигурации.
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/*.h"
    "${CMAKE_SOURCE_DIR}/src/*.hpp"
)

add_executable(${APP_NAME} ${SOURCES})

# Чтобы работали #include "Cere/Application.h"
target_include_directories(${APP_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")

set_target_properties(${APP_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}"
)