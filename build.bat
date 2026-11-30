@echo off
REM ==========================================================================
REM  build.bat - build Zanphar's GTX Broadcaster and put the binaries in the
REM              project root.
REM
REM  Toolchain: CMake 3.20+ with Ninja and MinGW-w64 g++ (the C++17 app, the
REM  two camera DLLs and the installer need nothing else - no Python).
REM
REM  What it does:
REM    1  locate the toolchain (PATH first, then C:\mingw64\bin)
REM    2  configure build-cpp\ (Release) - skipped when already configured
REM    3  compile everything
REM    4  copy the products into this folder
REM    5  report what was produced
REM
REM  Usage: build.bat [--reconfigure] [--no-pause]
REM    --reconfigure  re-run the CMake configure step even if a cache exists
REM    --no-pause     do not wait for a key at the end (unattended runs)
REM
REM  Log: build.log (next to this file)
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
pushd "%HERE%" || (echo cannot enter "%HERE%" & exit /b 1)
set "LOG=%HERE%\build.log"
set "BUILD=%HERE%\build-cpp"
set "RECONFIG=0"
set "NOPAUSE="

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--reconfigure" set "RECONFIG=1"
if /i "%~1"=="--no-pause" set "NOPAUSE=1"
shift
goto :parse
:parsed

> "%LOG%" echo ==== build.bat invoked %DATE% %TIME% ====
call :log "project : %HERE%"
call :log "log file: %LOG%"

REM --- 1: toolchain ---------------------------------------------------------
call :log "(1/5) looking for the toolchain"
set "CMAKE="
for /f "delims=" %%c in ('where cmake 2^>nul') do if not defined CMAKE set "CMAKE=%%c"
if not defined CMAKE if exist "C:\mingw64\bin\cmake.exe" set "CMAKE=C:\mingw64\bin\cmake.exe"
if not defined CMAKE (
    call :log "      ERROR: cmake not found - install CMake 3.20+ or put it on PATH"
    goto :fail
)
call :log "      cmake : !CMAKE!"

where ninja >nul 2>&1
if errorlevel 1 (
    if exist "C:\mingw64\bin\ninja.exe" set "PATH=C:\mingw64\bin;!PATH!"
)
where g++ >nul 2>&1
if errorlevel 1 (
    if exist "C:\mingw64\bin\g++.exe" set "PATH=C:\mingw64\bin;!PATH!"
)
where ninja >nul 2>&1
if errorlevel 1 (
    call :log "      ERROR: ninja not found (CMake needs it for the Ninja generator)"
    goto :fail
)
where g++ >nul 2>&1
if errorlevel 1 (
    call :log "      ERROR: g++ not found - install MinGW-w64 (or put C:\mingw64\bin on PATH)"
    goto :fail
)
for /f "delims=" %%v in ('g++ -dumpversion') do call :log "      g++   : %%v"

REM --- 2: configure ---------------------------------------------------------
if "%RECONFIG%"=="1" goto :configure
if exist "%BUILD%\CMakeCache.txt" (
    call :log "(2/5) already configured - reusing %BUILD% (pass --reconfigure to redo it)"
    goto :build
)
:configure
call :log "(2/5) configuring %BUILD% (Release)"
"%CMAKE%" -S "%HERE%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      configure FAILED - see the tail of %LOG%"
    goto :fail
)
call :log "      configure ok"

REM --- 3: build -------------------------------------------------------------
:build
call :log "(3/5) compiling"
"%CMAKE%" --build "%BUILD%" >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      build FAILED - see the tail of %LOG%"
    goto :fail
)
call :log "      build ok"

REM --- 4: products in the root ---------------------------------------------
call :log "(4/5) copying the products into %HERE%"
set "MISSING=0"
for %%p in (GTXBroadcast.exe GTXBroadcast-cli.exe ZanpharSetup.exe ZanpharVcam.dll ZanpharVcamMF.dll) do (
    if exist "%BUILD%\%%p" (
        copy /Y "%BUILD%\%%p" "%HERE%\%%p" >nul 2>&1
        if errorlevel 1 (
            call :log "      could not copy %%p (is it running? close the app and retry)"
            set "MISSING=1"
        ) else (
            for %%s in ("%HERE%\%%p") do call :log "      %%p  (%%~zs bytes)"
        )
    ) else (
        call :log "      %%p was not built"
        set "MISSING=1"
    )
)

REM --- 4b: ONNX runtime for person segmentation + face tracking -------------
if exist "%HERE%\third_party\onnxruntime\onnxruntime.dll" (
    copy /Y "%HERE%\third_party\onnxruntime\onnxruntime.dll" "%HERE%\onnxruntime.dll" >nul 2>&1
    call :log "      onnxruntime.dll copied (models stay in .\models)"
) else (
    call :log "      onnxruntime.dll missing - segmentation/face tracking stays off"
)

REM --- 5: verdict -----------------------------------------------------------
call :log "(5/5) done"
if "%MISSING%"=="1" (
    call :log "one or more products are missing - run build.bat --reconfigure if this persists"
    goto :fail
)
call :log "run it with: %HERE%\GTXBroadcast.exe"
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

:fail
call :log "build did not complete - see %LOG%"
popd
if not defined NOPAUSE pause
endlocal & exit /b 1

REM ==========================================================================
REM  Helpers
REM ==========================================================================
:log
REM Timestamped line to console and log. The text travels through a variable
REM and is echoed with delayed expansion so '&' or '>' inside a path cannot
REM split the line into a second command.
call :stamp
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0

:stamp
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0
