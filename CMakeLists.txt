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
add_subdirectory(external/cpp-httplib)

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

# Создаем проект в VS, передавая исходники и веб-файлы
add_executable(${APP_NAME} ${SOURCES} ${WEB_FILES})

target_include_directories(${APP_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src")

target_compile_definitions(${APP_NAME} PRIVATE
    CPPHTTPLIB_WEBSOCKET_SUPPORT
)

target_link_libraries(${APP_NAME} PRIVATE
    spdlog::spdlog
    nlohmann_json::nlohmann_json
    httplib::httplib
)

# Куда сохранять скомпилированный .exe файл
set_target_properties(${APP_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_SOURCE_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}"
)

# Автоматически прописываем «Рабочий каталог» в свойствах проекта Visual Studio
set_target_properties(${APP_NAME} PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Копирование (опционально, если нужно изолировать бинарник в будущем)
# add_custom_command(TARGET ${APP_NAME} POST_BUILD
#     COMMAND ${CMAKE_COMMAND} -E copy_directory
#     "${CMAKE_SOURCE_DIR}/web"
#     "$<TARGET_FILE_DIR:${APP_NAME}>/web_dist"
#     COMMENT "Copying web assets next to the executable..."
# )
