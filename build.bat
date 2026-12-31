@echo off
setlocal

set ARCH=x64
if "%1"=="x86" set ARCH=x86

rem --- C++ backend build ---
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -A %ARCH%
cmake --build build --config Release --verbose

exit
rem --- Frontend build (Vue/Vite) ---
cd frontend
call npm run build
cd ..

rem --- Copy built frontend assets to web/ ---
if not exist web\dist mkdir web\dist
xcopy /E /I frontend\dist\* web\dist\

echo === Done! Binaries in ./platform/, frontend assets in web/dist/ ===