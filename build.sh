#!/usr/bin/env bash
# Universal build script for Smart Hammer (SHam) on Linux and macOS.
#
# Usage / Примеры запуска:
#   ./build.sh                  # Release build (default)
#   ./build.sh Debug            # Debug build
#   ./build.sh Release arm64    # Target specific architecture (macOS: arm64/x86_64, Linux: aarch64/x86_64)

set -euo pipefail

# --- 1. Разбор аргументов ---
BUILD_TYPE="Release"
TARGET_ARCH=""

for arg in "$@"; do
    case "$arg" in
        Debug|Release|RelWithDebInfo) BUILD_TYPE="$arg" ;;
        x86_64|arm64|aarch64)         TARGET_ARCH="$arg" ;;
        -h|--help)
            echo "Usage: ./build.sh [Release|Debug|RelWithDebInfo] [x86_64|arm64|aarch64]"
            exit 0
            ;;
        *)
            echo "Unknown argument / Неизвестный аргумент: $arg" >&2
            exit 2
            ;;
    esac
done

# --- 2. Определение ОС и проверка инструментов ---
OS_NAME="$(uname -s)"
command -v cmake >/dev/null 2>&1 || { echo "Error: cmake not found / Не найден cmake" >&2; exit 1; }

CXX="${CXX:-}"
if [ -z "$CXX" ]; then
    if command -v clang++ >/dev/null 2>&1; then
        CXX="$(command -v clang++)"
    elif command -v g++ >/dev/null 2>&1; then
        CXX="$(command -v g++)"
    else
        echo "Error: C++20 compiler (clang++ or g++) not found" >&2
        exit 1
    fi
fi

# --- 3. Настройка параметров под конкретную ОС ---
CMAKE_ARGS=(
    -S .
    -B build
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    -DCMAKE_CXX_COMPILER="$CXX"
)

if [ "$OS_NAME" = "Darwin" ]; then
    # macOS
    command -v xcodebuild >/dev/null 2>&1 || { echo "Error: Xcode Command Line Tools required" >&2; exit 1; }
    JOBS="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
    
    if [ -n "$TARGET_ARCH" ]; then
        [ "$TARGET_ARCH" = "aarch64" ] && TARGET_ARCH="arm64"
        CMAKE_ARGS+=(-DCMAKE_OSX_ARCHITECTURES="$TARGET_ARCH")
    fi
elif [ "$OS_NAME" = "Linux" ]; then
    # Linux
    JOBS="$(nproc 2>/dev/null || echo 4)"
    
    if [ -n "$TARGET_ARCH" ]; then
        [ "$TARGET_ARCH" = "arm64" ] && TARGET_ARCH="aarch64"
        CMAKE_ARGS+=(-DCMAKE_SYSTEM_PROCESSOR="$TARGET_ARCH")
    fi
else
    echo "Unsupported OS / Неподдерживаемая ОС: $OS_NAME" >&2
    exit 1
fi

# --- 4. Конфигурация и сборка C++ бэкенда ---
echo "=== Smart Hammer ($OS_NAME) ==="
echo "Build Type / Тип:     $BUILD_TYPE"
echo "Arch / Архитектура:   ${TARGET_ARCH:-native ($(uname -m))}"
echo "Compiler / Компилятор: $CXX"
echo "Threads / Потоки:     $JOBS"

cmake "${CMAKE_ARGS[@]}"
cmake --build build --config "$BUILD_TYPE" -j "$JOBS"

# --- 5. Сборка фронтенда (Vue/Vite) и копирование в web/dist/ ---
echo "=== Frontend build ==="
cd frontend
if [ ! -d "node_modules" ]; then
    echo "Error: frontend/node_modules missing. Run: npm install" >&2
    exit 1
fi
npm run build
cd ..

if [ -d "frontend/dist" ]; then
    echo "Copying frontend/dist -> web/dist/"
    mkdir -p web/dist
    cp -r frontend/dist/. web/dist/
else
    echo "Warning: frontend/dist not found" >&2
fi

echo "=== Done! Binary in ./platform/, frontend assets in web/dist/ ==="
