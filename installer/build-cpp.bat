@echo off
REM GTX Broadcast C++ - native build (no Python required)
REM Toolchain: MinGW g++ 16 + CMake 3.20 + Ninja (already on this machine)
setlocal
cmake -S .. -B ..\build-cpp -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build ..\build-cpp
echo.
echo C++ app: ..\build-cpp\GTXBroadcast.exe (127KB native, GTX+RTX)
echo CLI:     ..\build-cpp\GTXBroadcast-cli.exe
echo Smoke:   ..\build-cpp\gtx_smoke.exe
echo Next: compile installer\GTXBroadcast-cpp.iss with Inno Setup 7
pause
endlocal
