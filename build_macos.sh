#!/usr/bin/env bash
# Скрипт сборки Smart Hammer под macOS.
#
# Пример:
#   ./build_macos.sh            # сборка по умолчанию (Release)
#   ./build_macos.sh Debug      # отладка
#   ./build_macos.sh Release arm64     # сборка для Apple Silicon
#   ./build_macos.sh Release x86_64    # сборка для Intel
set -euo pipefail

# --- Разбор аргументов ---
BUILD_TYPE="Release"
TARGET_ARCH=""
for arg in "$@"; do
    case "$arg" in
        Debug|Release|RelWithDebInfo) BUILD_TYPE="$arg" ;;
        x86_64|arm64)                 TARGET_ARCH="$arg" ;;
        *) echo "Неизвестный аргумент: $arg" >&2; exit 2 ;;
    esac
done

# --- Проверка инструментов ---
command -v cmake >/dev/null 2>&1 || { echo "Не найден cmake" >&2; exit 1; }
command -v xcodebuild >/dev/null 2>&1 || { echo "Требуется Xcode (для clang и SDK)" >&2; exit 1; }

CXX="${CXX:-}"
if [ -z "$CXX" ]; then
    CXX="$(command -v clang++)" || { echo "Не найден clang++" >&2; exit 1; }
fi
echo "Используется компилятор: $CXX"

# --- Определение архитектуры по железу, если не задана явно ---
if [ -z "$TARGET_ARCH" ]; then
    case "$(uname -m)" in
        arm64)  TARGET_ARCH="arm64" ;;
        x86_64) TARGET_ARCH="x86_64" ;;
        *)      echo "Неподдерживаемая архитектура: $(uname -m)" >&2; exit 1 ;;
    esac
fi

SYS_PROC=""
if [ "$TARGET_ARCH" = "arm64" ]; then
    SYS_PROC="arm64"
fi

# --- Выбор CMake ---
CMAKE="${CMAKE:-}"
if [ -z "$CMAKE" ]; then
    CMAKE="$(command -v cmake3 || true)"
fi
[ -z "$CMAKE" ] && CMAKE="$(command -v cmake)"

BUILD_DIR="build-macos"
rm -rf "$BUILD_DIR"

echo "=== Smart Hammer (macOS) ==="
echo "Тип:        $BUILD_TYPE"
echo "Архитектура: $TARGET_ARCH"
echo "CMake:      $CMAKE"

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

echo "=== Готово: бинарь в build-macos/ ==="
find "$BUILD_DIR" -maxdepth 2 -type f -name 'SHam' -print
