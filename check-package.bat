@echo off
REM ==========================================================================
REM  check-package.bat - prove the source package still builds.
REM
REM  dist.bat has to be kept in step with CMakeLists.txt by hand, and it was
REM  not: the package shipped without third_party\onnxruntime\onnxruntime_c_api.h
REM  and every source zip it made configured and then died with
REM      fatal error: onnxruntime_c_api.h: No such file or directory
REM  Nothing failed at packaging time, because the package was only ever built
REM  when somebody unzipped it. This runs the whole thing on its own.
REM
REM  What it does:
REM    1  locate the toolchain (as build.bat does)
REM    2  dist.bat into a scratch folder - the tree's own dist\ and dist.log
REM       are not touched
REM    3  the packaged source is byte-identical to the working tree (a stale
REM       copy is exactly what an edit must never land in)
REM    4  the packaged tree configures and builds with nothing else present
REM    5  the installer it built passes its /SELFTEST= payload check
REM    6  the ONNX payload works: onnxruntime.dll opens, and both models
REM       create a session, or the check names the file that does not
REM
REM  Usage: check-package.bat [--quick] [--keep] [--no-pause]
REM    --quick     build GTXBroadcast + ZanpharSetup only (skips the probes)
REM    --keep      keep the scratch folder and print where it is
REM    --no-pause  do not wait for a key at the end (unattended runs)
REM
REM  Log : check-package.log (next to this file)
REM  Exit: 0 the package builds, 1 it does not
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
pushd "%HERE%" || (echo cannot enter "%HERE%" & exit /b 1)
set "LOG=%HERE%\check-package.log"
set "SCRATCH=%TEMP%\gtx-pkgcheck"
set "PKG=%SCRATCH%\dist"
set "BUILD=%SCRATCH%\build"
set "NOPAUSE="
set "KEEP="
set "QUICK="
set "FAILED=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--quick" set "QUICK=1"
if /i "%~1"=="--keep" set "KEEP=1"
if /i "%~1"=="--no-pause" set "NOPAUSE=1"
shift
goto :parse
:parsed

> "%LOG%" echo ==== check-package.bat invoked %DATE% %TIME% ====
call :log "project : %HERE%"
call :log "log file: %LOG%"

REM --- 1: toolchain ---------------------------------------------------------
call :log "(1/6) looking for the toolchain"
set "CMAKE="
for /f "delims=" %%c in ('where cmake 2^>nul') do if not defined CMAKE set "CMAKE=%%c"
if not defined CMAKE if exist "C:\mingw64\bin\cmake.exe" set "CMAKE=C:\mingw64\bin\cmake.exe"
if not defined CMAKE (
    call :log "      ERROR: cmake not found - install CMake 3.20+ or put it on PATH"
    goto :fail
)
where ninja >nul 2>&1
if errorlevel 1 if exist "C:\mingw64\bin\ninja.exe" set "PATH=C:\mingw64\bin;!PATH!"
where g++ >nul 2>&1
if errorlevel 1 if exist "C:\mingw64\bin\g++.exe" set "PATH=C:\mingw64\bin;!PATH!"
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
call :log "      cmake : !CMAKE!"

REM --- 2: package into scratch ---------------------------------------------
call :log "(2/6) packaging into %PKG%"
if exist "%SCRATCH%" rd /s /q "%SCRATCH%" >> "%LOG%" 2>&1
mkdir "%SCRATCH%" 2>nul
if not exist "%SCRATCH%" (
    call :log "      ERROR: could not create %SCRATCH%"
    goto :fail
)
call "%HERE%\dist.bat" "--out=%PKG%" "--log=%SCRATCH%\dist.log" --no-pause >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      FAILED: dist.bat returned an error (its log: %SCRATCH%\dist.log)"
    set "FAILED=1"
    goto :verdict
)
if not exist "%PKG%\CMakeLists.txt" (
    call :log "      FAILED: dist.bat reported success but %PKG%\CMakeLists.txt is missing"
    set "FAILED=1"
    goto :verdict
)
REM The two files an edit must never land in the wrong copy of, plus the header
REM whose absence started this: the build below would only catch it later.
set "STALE=0"
for %%f in (CMakeLists.txt src\app_win32.cpp tests\smoke.cpp installer\setup.cpp) do (
    if exist "%HERE%\%%f" (
        if not exist "%PKG%\%%f" (
            call :log "      FAILED: %%f is not in the package"
            set "STALE=1"
        ) else (
            fc /b "%HERE%\%%f" "%PKG%\%%f" >nul 2>&1
            if errorlevel 1 (
                call :log "      FAILED: %%f in the package differs from the working tree"
                set "STALE=1"
            )
        )
    )
)
for %%f in (third_party\onnxruntime\onnxruntime_c_api.h models\person.onnx models\face.onnx) do (
    if not exist "%PKG%\%%f" (
        call :log "      FAILED: %%f is not in the package - the build needs it"
        set "STALE=1"
    )
)
if "%STALE%"=="1" (
    set "FAILED=1"
    goto :verdict
)
call :log "      packaged source matches the working tree"

REM --- 3: configure the package on its own ----------------------------------
call :log "(3/6) configuring %BUILD%"
"%CMAKE%" -S "%PKG%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      FAILED: the packaged tree does not configure"
    set "FAILED=1"
    goto :verdict
)

REM --- 4: build it ----------------------------------------------------------
if "%QUICK%"=="1" (
    call :log "(4/6) building GTXBroadcast + ZanpharSetup (--quick)"
    "%CMAKE%" --build "%BUILD%" --target GTXBroadcast ZanpharSetup >> "%LOG%" 2>&1
) else (
    call :log "(4/6) building every target"
    "%CMAKE%" --build "%BUILD%" >> "%LOG%" 2>&1
)
if errorlevel 1 (
    call :log "      FAILED: the packaged tree does not build (see %LOG%)"
    set "FAILED=1"
    goto :verdict
)
for %%p in (GTXBroadcast.exe ZanpharSetup.exe ZanpharVcam.dll ZanpharVcamMF.dll) do (
    if not exist "%BUILD%\%%p" (
        call :log "      FAILED: %%p was not produced"
        set "FAILED=1"
    )
)
if "%FAILED%"=="1" goto :verdict

REM --- 5: the installer it produced can unpack its own payload --------------
call :log "(5/6) installer selftest"
start /wait "" "%BUILD%\ZanpharSetup.exe" /S /SELFTEST="%SCRATCH%\selftest" >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      FAILED: ZanpharSetup /SELFTEST= failed (payload resource missing?)"
    set "FAILED=1"
    goto :verdict
)
if not exist "%SCRATCH%\selftest\GTXBroadcast.exe" (
    call :log "      FAILED: the selftest extracted nothing"
    set "FAILED=1"
    goto :verdict
)
call :log "      installer selftest ok"

REM --- 6: the ONNX payload really runs --------------------------------------
REM The source package carries the two models but not the 12 MB runtime (see
REM dist.bat), so the installer built from it above embeds no ONNX payload and
REM its /SELFTEST= extraction cannot show one. What ships has all three, so
REM assemble that folder here - the exe built from the package, the runtime
REM from the tree release.bat bundles, the models from the package - and let
REM the app load it. --vision-selftest is the app's own loader
REM (AiVision::load): it opens onnxruntime.dll and creates a session for each
REM model, so a file that is missing or cannot execute fails here instead of
REM on a user's machine.
call :log "(6/6) ONNX payload"
set "PAYLOAD=%SCRATCH%\payload"
if exist "%PAYLOAD%" rd /s /q "%PAYLOAD%" >> "%LOG%" 2>&1
mkdir "%PAYLOAD%\models" 2>nul
copy /Y "%BUILD%\GTXBroadcast.exe" "%PAYLOAD%\" >nul 2>&1
if not exist "%PAYLOAD%\GTXBroadcast.exe" (
    call :log "      FAILED: GTXBroadcast.exe could not be staged"
    set "FAILED=1"
    goto :verdict
)
if not exist "%HERE%\third_party\onnxruntime\onnxruntime.dll" (
    call :log "      FAILED: onnxruntime.dll is not in this tree - the shipped payload cannot be proven"
    set "FAILED=1"
    goto :verdict
)
copy /Y "%HERE%\third_party\onnxruntime\onnxruntime.dll" "%PAYLOAD%\" >nul 2>&1
if not exist "%PAYLOAD%\onnxruntime.dll" (
    call :log "      FAILED: onnxruntime.dll could not be staged"
    set "FAILED=1"
    goto :verdict
)
set "PAYFAIL=0"
for %%m in (person.onnx face.onnx) do (
    if not exist "%PKG%\models\%%m" (
        call :log "      FAILED: models\%%m is not in the package"
        set "PAYFAIL=1"
    ) else (
        copy /Y "%PKG%\models\%%m" "%PAYLOAD%\models\" >nul 2>&1
        if not exist "%PAYLOAD%\models\%%m" (
            call :log "      FAILED: models\%%m could not be staged"
            set "PAYFAIL=1"
        )
    )
)
if "%PAYFAIL%"=="1" (
    set "FAILED=1"
    goto :verdict
)
REM /B matters: a plain start hands a GUI exe a fresh console, so the report
REM below would come back empty. The exit code is unaffected.
REM The same switch a package owner can run by hand. Exit 0 = both sessions
REM opened, 1 = person segmentation (onnxruntime.dll or models\person.onnx),
REM 2 = models\face.onnx. Its report lands in the log either way, so a failure
REM says which file and why.
set "VIZ=%SCRATCH%\vision.txt"
start /wait /b "" "%PAYLOAD%\GTXBroadcast.exe" --vision-selftest > "%VIZ%" 2>&1
set "VISCODE=%ERRORLEVEL%"
type "%VIZ%" >> "%LOG%" 2>&1
if "%VISCODE%"=="0" (
    call :log "      onnxruntime.dll and both models load and create a session"
) else (
    if "%VISCODE%"=="1" call :log "      FAILED: person segmentation cannot run - onnxruntime.dll or models\person.onnx cannot execute"
    if "%VISCODE%"=="2" call :log "      FAILED: models\face.onnx cannot execute"
    if not "%VISCODE%"=="1" if not "%VISCODE%"=="2" call :log "      FAILED: --vision-selftest exited !VISCODE!"
    set "FAILED=1"
    goto :verdict
)

:verdict
if "%FAILED%"=="1" goto :fail
call :log "package check PASSED - the source package builds, its installer unpacks, and its ONNX payload runs"
if defined KEEP call :log "scratch kept: %SCRATCH%"
if not defined KEEP rd /s /q "%SCRATCH%" >> "%LOG%" 2>&1
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

:fail
call :log "package check FAILED"
echo.
echo Lines that mention an error, from %LOG% :
findstr /i /c:"FAILED:" /c:"ERROR" /c:"fatal error" /c:"No such file" "%LOG%"
if defined KEEP call :log "scratch kept: %SCRATCH%"
if not defined KEEP rd /s /q "%SCRATCH%" >> "%LOG%" 2>&1
popd
if not defined NOPAUSE pause
endlocal & exit /b 1

:log
call :stamp
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0

:stamp
for /f "tokens=1-2 delims=:." %%a in ("%TIME: =0%") do set "TS=%%a:%%b"
exit /b 0
