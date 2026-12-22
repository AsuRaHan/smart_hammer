cmake_minimum_required(VERSION 3.16)
if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)
endif()
# Разрешаем создание дублирующих целевых (для работы с несколькими tree-sitter грамматиками)
set(ALLOW_DUPLICATE_CUSTOM_TARGETS ON)

set(APP_NAME SHam)

# Версия сборки берётся из тега Git (vMAJOR.MINOR.PATCH), если доступен; иначе дефолтная 0.2.0
set(DEFAULT_VERSION 0.2.0)
set(GIT_TAG "")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" describe --tags --abbrev=0
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE GIT_TAG
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REGEX MATCH "^v([0-9]+\\.[0-9]+\\.[0-9]+)$" _ "${GIT_TAG}")
    if(_ AND GIT_TAG)
        set(GIT_TAG "${CMAKE_MATCH_1}")
    endif()
endif()
if(NOT GIT_TAG)
    set(GIT_TAG "${DEFAULT_VERSION}")
endif()
project(${APP_NAME} VERSION ${GIT_TAG} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# macOS: устанавливаем минимальный deployment target, иначе на новых macOS
# могут не быть доступны системные заголовки OpenSSL/libssh2.
if(APPLE)
    if("${CMAKE_SYSTEM_VERSION}" MATCHES "^1[0-9]")
        set(DEPLOY_TARGET "10.15")
    else()
        set(DEPLOY_TARGET "11.0")
    endif()
    set(BUILD_MACOSX_DEPLOYMENT_TARGET "${DEPLOY_TARGET}" CACHE STRING "" FORCE)
endif()

# Проверка архитектуры
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(ARCHITECTURE "x64")
else()
    set(ARCHITECTURE "x86")
endif()
message(STATUS "Building for architecture: ${ARCHITECTURE}")

# Find OpenSSL for HTTPS support in httplib
if(WIN32)
    set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()
find_package(OpenSSL REQUIRED)

# libssh2 собирается статически поверх OpenSSL. На Windows он сам находит
# системный OpenSSL; на Linux/macOS нужно явно привязать к тому же OpenSSL,
# что уже нашёл find_package(OpenSSL) выше (это не дублирует зависимости и
# не вызывает конфликтов, т.к. OpenSSL::Crypto — ссылка на системную библиотеку).
if(NOT WIN32)
    target_link_libraries(libssh2::libssh2 PUBLIC OpenSSL::Crypto)
endif()


# --- external/spdlog ---
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
add_subdirectory(external/spdlog EXCLUDE_FROM_ALL)

# --- external/nlohmann_json ---
add_subdirectory(external/json EXCLUDE_FROM_ALL)

# --- external/cpp-httplib ---
add_subdirectory(external/cpp-httplib EXCLUDE_FROM_ALL)

# --- external/libssh2 (SSH-клиент, статическая сборка поверх OpenSSL) ---
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON  CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING     OFF CACHE BOOL "" FORCE)
set(CRYPTO_BACKEND    OpenSSL CACHE STRING "" FORCE)
set(ENABLE_ZLIB_COMPRESSION OFF CACHE BOOL "" FORCE)
add_subdirectory(external/libssh2 EXCLUDE_FROM_ALL)

# --- external/hnswlib (vector index for RAG) ---
add_library(hnswlib INTERFACE)
add_library(hnswlib::hnswlib ALIAS hnswlib)
target_include_directories(hnswlib INTERFACE "${CMAKE_SOURCE_DIR}/external/hnswlib")

# --- Включаем поддержку языка C ---
enable_language(C)

# --- external/tree-sitter (ЯДРО) ---
add_library(tree_sitter_core STATIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter/lib/src/lib.c"
)
target_include_directories(tree_sitter_core PUBLIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter/lib/include"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter/lib/src"
)
# Принудительно устанавливаем язык C и стандарт C11 для ядра
set_target_properties(tree_sitter_core PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C
)

# --- external/tree-sitter-cpp ---
add_library(tree_sitter_cpp STATIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src/scanner.c"
)
target_include_directories(tree_sitter_cpp PUBLIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/bindings/c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/bindings/cpp"
)
set_target_properties(tree_sitter_cpp PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C
)

# --- external/tree-sitter-javascript ---
add_library(tree_sitter_javascript STATIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/scanner.c"
)
target_include_directories(tree_sitter_javascript PUBLIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/bindings/c/tree_sitter"
)
set_source_files_properties(
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/scanner.c"
    PROPERTIES LANGUAGE C
)

# --- external/tree-sitter-php ---
add_library(tree_sitter_php STATIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/scanner.c"
)
target_include_directories(tree_sitter_php PUBLIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/bindings/c/tree_sitter"
)
set_source_files_properties(
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/scanner.c"
    PROPERTIES LANGUAGE C
)

# --- external/tree-sitter-markdown ---
add_library(tree_sitter_markdown STATIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src/scanner.c"
)
target_include_directories(tree_sitter_markdown PUBLIC
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src"
)
set_target_properties(tree_sitter_markdown PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    LINKER_LANGUAGE C
)

# --- КРИТИЧЕСКИ ВАЖНО: Принудительно указываем язык C для всех .c файлов ---
# Это нужно, чтобы MSVC не пытался компилировать их как C++
set_source_files_properties(
    "${CMAKE_SOURCE_DIR}/external/tree-sitter/lib/src/lib.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src/parser.c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src/scanner.c"
    PROPERTIES LANGUAGE C
)

# --- наш проект: Исходный код C++ ---
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/*.h"
    "${CMAKE_SOURCE_DIR}/src/*.hpp"
)

# --- Наш проект: Веб-файлы (HTML, JS, CSS) ---
file(GLOB_RECURSE WEB_FILES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/web/*.html"
    "${CMAKE_SOURCE_DIR}/web/*.js"
    "${CMAKE_SOURCE_DIR}/web/*.css"
)

# --- Настройка фильтров Visual Studio для веб-файлов ---
foreach(FILE IN LISTS WEB_FILES)
    file(RELATIVE_PATH REL_PATH "${CMAKE_SOURCE_DIR}/web" "${FILE}")
    get_filename_component(DIR_PATH "${REL_PATH}" DIRECTORY)
    string(REPLACE "/" "\\" VS_DIR "${DIR_PATH}")
    if(VS_DIR)
        source_group("web\\${VS_DIR}" FILES "${FILE}")
    else()
        source_group("web" FILES "${FILE}")
    endif()
endforeach()

# Создаем проект в VS
add_executable(${APP_NAME} ${SOURCES} ${WEB_FILES})

# --- Специфичные настройки для Windows (Манифест UTF-8) ---
if(WIN32)
    target_sources(${APP_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app.manifest")
    if(MSVC)
        target_link_options(${APP_NAME} PRIVATE "/MANIFEST:EMBED")
    endif()
endif()

# --- Пути включения для нашего приложения ---
target_include_directories(${APP_NAME} PRIVATE 
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/bindings/c"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-cpp/bindings/cpp"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-javascript/bindings/c/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/php/src/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-php/bindings/c/tree_sitter"
    "${CMAKE_SOURCE_DIR}/external/tree-sitter-markdown/tree-sitter-markdown/src"
    "${CMAKE_SOURCE_DIR}/external/libssh2/include"
)

target_compile_definitions(${APP_NAME} PRIVATE
    CPPHTTPLIB_OPENSSL_SUPPORT
    CPPHTTPLIB_WEBSOCKET_SUPPORT
)

target_link_libraries(${APP_NAME} PRIVATE
    spdlog::spdlog
    nlohmann_json::nlohmann_json
    httplib::httplib
    tree_sitter_core
    tree_sitter_cpp
    tree_sitter_javascript
    tree_sitter_php
    tree_sitter_markdown
    hnswlib::hnswlib
    OpenSSL::SSL 
    OpenSSL::Crypto
    libssh2::libssh2
)

if(WIN32)
    target_link_libraries(${APP_NAME} PRIVATE ws2_32 crypt32 bcrypt)
endif()

if(NOT WIN32)
    # На Linux/macOS сохраняем бинарь в подпапку platform/, чтобы не мешать
    # исходникам в корне.
    set(_OUT_DIR "${CMAKE_SOURCE_DIR}/platform")
else()
    set(_OUT_DIR "${CMAKE_SOURCE_DIR}")
endif()

set_target_properties(${APP_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY         "${_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_OUT_DIR}"
)

# Рабочий каталог для отладки в Visual Studio (только Windows)
if(WIN32)
    set_target_properties(${APP_NAME} PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    )
endif()

# Установка и упаковка релиза через CPack
install(TARGETS ${APP_NAME} RUNTIME DESTINATION ".")
install(DIRECTORY "${CMAKE_SOURCE_DIR}/web" DESTINATION ".")
install(FILES "${CMAKE_SOURCE_DIR}/config.example.json" DESTINATION ".")
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE.md" DESTINATION ".")
install(FILES "${CMAKE_SOURCE_DIR}/README.md" DESTINATION ".")

if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    set(CPACK_NSIS_PACKAGE_NAME "Smart Hammer")
    set(CPACK_NSIS_DISPLAY_NAME "Smart Hammer")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
elseif(APPLE)
    set(CPACK_GENERATOR "TGZ")
else()
    set(CPACK_GENERATOR "TGZ;DEB")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Smart Hammer")
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libssl3 | libssl1.1")
endif()

set(CPACK_PACKAGE_NAME "SmartHammer")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Local autonomous AI coding assistant")
set(CPACK_PACKAGE_VENDOR "Smart Hammer")
set(CPACK_PACKAGE_FILE_NAME "SmartHammer-${CPACK_PACKAGE_VERSION}-${CMAKE_SYSTEM_NAME}-${ARCHITECTURE}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "SmartHammer")

include(CPack)