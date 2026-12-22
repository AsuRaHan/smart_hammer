#!/usr/bin/env bash
# Скрипт сборки Smart Hammer под Linux.
#
# Пример:
#   ./build_linux.sh            # сборка по умолчанию (Release, x86_64)
#   ./build_linux.sh Debug      # отладка
#   ./build_linux.sh Release aarch64   # сборка под ARM64
set -euo pipefail

# --- Разбор аргументов ---
BUILD_TYPE="Release"
TARGET_ARCH=""
for arg in "$@"; do
    case "$arg" in
        Debug|Release|RelWithDebInfo) BUILD_TYPE="$arg" ;;
        x86_64|aarch64|arm64|i386)    TARGET_ARCH="$arg" ;;
        *) echo "Неизвестный аргумент: $arg" >&2; exit 2 ;;
    esac
done

# --- Проверка инструментов ---
command -v cmake >/dev/null 2>&1 || { echo "Не найден cmake" >&2; exit 1; }
# gcc-12+ или clang-14+ поддерживают C++20; clang-16+ — надёжнее.
CXX="${CXX:-}"
if [ -z "$CXX" ]; then
    if command -v clang++ >/dev/null 2>&1; then
        CXX="$(command -v clang++)"
    elif command -v g++ >/dev/null 2>&1; then
        CXX="$(command -v g++)"
    else
        echo "Не найден компилятор C++ (нужен gcc-12+/clang-14+)" >&2
        exit 1
    fi
fi
echo "Используется компилятор: $CXX"

# --- Выбор архитектуры для флага CMAKE_SYSTEM_PROCESSOR ---
case "$TARGET_ARCH" in
    aarch64|arm64) SYS_PROC="aarch64" ;;
    x86_64|i386)   SYS_PROC="" ;;   # оставить авто
    "")            SYS_PROC="" ;;
esac

# --- Выбор дистрибутива CMake (если в системе несколько) ---
CMAKE="${CMAKE:-}"
if [ -z "$CMAKE" ] && [ "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)" -gt 1 ]; then
    CMAKE="$(command -v cmake3 || true)"
fi
[ -z "$CMAKE" ] && CMAKE="$(command -v cmake)"

BUILD_DIR="build-linux"
rm -rf "$BUILD_DIR"

echo "=== Smart Hammer (Linux) ==="
echo "Тип:       $BUILD_TYPE"
echo "Архитектура: ${TARGET_ARCH:-авто}"
echo "CMake:     $CMAKE"

if [ -n "$SYS_PROC" ]; then
    cmake -S . -B "$BUILD_DIR" \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DCMAKE_SYSTEM_PROCESSOR="$SYS_PROC" \
        -DCMAKE_CXX_COMPILER="$CXX"
else
    cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DCMAKE_CXX_COMPILER="$CXX"
fi

echo "Сборка..."
cmake --build "$BUILD_DIR" --config "$BUILD_TYPE" -j "$(nproc 2>/dev/null || echo 4)"

echo "=== Готово: бинарь в build-linux/ ==="
find "$BUILD_DIR" -maxdepth 2 -type f -name 'SHam' -print
