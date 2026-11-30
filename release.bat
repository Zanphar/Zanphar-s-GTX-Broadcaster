@echo off
REM ==========================================================================
REM  release.bat - build the three files the download page serves, from the
REM                current build output, and refresh the page's numbers.
REM
REM  The portable ZIP used to be assembled by hand, so a file that dropped out
REM  of the list was noticed only by whoever unzipped it months later. Every
REM  input below is required: a missing one fails this script by name.
REM
REM  What it does:
REM    1  read the version from CMakeLists.txt (the one place that owns it)
REM    2  check build-cpp\ holds that version - run build.bat first if not
REM    3  assemble GTXBroadcaster-<ver>-portable\ from 17 named files
REM    4  zip it into website\downloads\GTXBroadcaster-<ver>-portable.zip
REM    5  run dist.bat, copy its src ZIP beside it
REM    6  copy (or compile) the Inno Setup installer beside them
REM    7  tools\release-page.ps1: SHA256SUMS.txt, sizes, hashes and file
REM       counts in website\download.html and website\index.html
REM
REM  No "goto" is used inside a parenthesized block: cmd re-runs such a block
REM  from its start, which turned the first version of this script into a loop.
REM
REM  Usage: release.bat [--no-pause]
REM    --no-pause  do not wait for a key at the end (unattended runs)
REM  Log: release.log
REM  Exit: 0 the three downloads match the page, 1 they do not
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
pushd "%HERE%" || (echo cannot enter "%HERE%" & exit /b 1)
set "LOG=%HERE%\release.log"
set "DL=%HERE%\website\downloads"
set "WEB=%HERE%\website"
set "STAGE=%TEMP%\gtx-release"
set "NOPAUSE="
set "VER="
set "FAILED="
set "COUNT=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--no-pause" set "NOPAUSE=1"
shift
goto :parse
:parsed

> "%LOG%" echo ==== release.bat invoked %DATE% %TIME% ====
call :log "project : %HERE%"
call :log "log file: %LOG%"

REM --- 1: version ----------------------------------------------------------
call :log "(1/7) version"
for /f "tokens=3" %%v in ('findstr /b /c:"project(GTXBroadcastCXX VERSION" "%HERE%\CMakeLists.txt" 2^>nul') do set "VER=%%v"
if not defined VER call :bail "      ERROR: could not read the version from CMakeLists.txt"
call :log "      version : !VER!"
set "PORTNAME=GTXBroadcaster-!VER!-portable"
set "SETUP=Setup-GTXBroadcast-CXX-!VER!.exe"

REM --- 2: build output -----------------------------------------------------
call :log "(2/7) build output"
for %%p in (GTXBroadcast.exe GTXBroadcast-cli.exe ZanpharVcam.dll ZanpharVcamMF.dll mf_register.exe) do call :need "build-cpp\%%p"
if defined FAILED call :bail "      build output is incomplete - run build.bat first"
REM The binaries must be the version being packaged, or the download would be
REM named 1.2.2 while carrying 1.2.1 code.
powershell -NoProfile -Command "(Get-Item '%HERE%\build-cpp\GTXBroadcast.exe').VersionInfo.FileVersion" 2>nul | findstr /c:"!VER!.0" >nul
if errorlevel 1 call :bail "      ERROR: build-cpp\GTXBroadcast.exe is not !VER!.0 - rebuild with build.bat"
call :log "      GTXBroadcast.exe reports !VER!.0"

REM --- 3: the portable folder, 17 named files ------------------------------
call :log "(3/7) assembling !PORTNAME!"
if exist "%STAGE%" rd /s /q "%STAGE%" >> "%LOG%" 2>&1
set "P=%STAGE%\!PORTNAME!"
mkdir "%P%\models" 2>nul
mkdir "%P%\docs" 2>nul
if not exist "%P%\docs" call :bail "      ERROR: could not create %STAGE%"
call :add build-cpp\GTXBroadcast.exe
call :add build-cpp\GTXBroadcast-cli.exe
call :add build-cpp\ZanpharVcam.dll
call :add build-cpp\ZanpharVcamMF.dll
call :add build-cpp\mf_register.exe
call :add third_party\onnxruntime\onnxruntime.dll
call :add third_party\onnxruntime\LICENSE
call :add models\person.onnx models
call :add models\face.onnx models
call :add models\README.md models
call :add docs\CONNECT_APPS.md docs
call :add docs\VERIFY.md docs
call :add docs\VIRTUAL_DEVICES.md docs
call :add README.md
call :add CHANGES.md
call :add LICENSE.md
call :add README-PORTABLE.txt
if defined FAILED call :bail "      one or more portable inputs are missing (listed above)"
call :log "      files staged: !COUNT!"

REM --- 4: the portable zip -------------------------------------------------
call :log "(4/7) compressing"
if exist "%DL%\!PORTNAME!.zip" del /q "%DL%\!PORTNAME!.zip" >nul 2>&1
powershell -NoProfile -Command "Compress-Archive -Path '%P%' -DestinationPath '%DL%\!PORTNAME!.zip' -Force" >> "%LOG%" 2>&1
if not exist "%DL%\!PORTNAME!.zip" call :bail "      ERROR: Compress-Archive did not produce !PORTNAME!.zip"
for %%f in ("%DL%\!PORTNAME!.zip") do call :log "      !PORTNAME!.zip  (%%~zf bytes)"

REM --- 5: the source package ----------------------------------------------
call :log "(5/7) source package (dist.bat)"
call "%HERE%\dist.bat" --no-pause >> "%LOG%" 2>&1
if errorlevel 1 call :bail "      ERROR: dist.bat failed - see %HERE%\dist.log"
if not exist "%HERE%\dist\GTXBroadcaster-!VER!-src.zip" call :bail "      ERROR: dist\GTXBroadcaster-!VER!-src.zip was not produced"
copy /Y "%HERE%\dist\GTXBroadcaster-!VER!-src.zip" "%DL%\" >nul 2>&1
if errorlevel 1 call :bail "      ERROR: could not copy the src ZIP into website\downloads"
for %%f in ("%DL%\GTXBroadcaster-!VER!-src.zip") do call :log "      GTXBroadcaster-!VER!-src.zip  (%%~zf bytes)"

REM --- 6: the installer ----------------------------------------------------
call :log "(6/7) installer"
if not exist "%HERE%\installer\Output\!SETUP!" call :makeinstaller
if not exist "%HERE%\installer\Output\!SETUP!" call :bail "      ERROR: !SETUP! is not in installer\Output"
copy /Y "%HERE%\installer\Output\!SETUP!" "%DL%\" >nul 2>&1
if errorlevel 1 call :bail "      ERROR: could not copy !SETUP! into website\downloads"
for %%f in ("%DL%\!SETUP!") do call :log "      !SETUP!  (%%~zf bytes)"

REM --- 7: hashes, SHA256SUMS.txt and the page -----------------------------
call :log "(7/7) checksums and the download page"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\release-page.ps1" -Downloads "%DL%" -Web "%WEB%" >> "%LOG%" 2>&1
if errorlevel 1 call :bail "      ERROR: tools\release-page.ps1 failed - see %LOG%"
for /f "delims=" %%l in ('type "%DL%\SHA256SUMS.txt"') do call :log "      %%l"

REM Downloads from another version only confuse a page that links exact names.
for %%f in ("%DL%\*.exe" "%DL%\*.zip") do call :prune "%%f"

call :log "downloads ready in %DL%"
rd /s /q "%STAGE%" >> "%LOG%" 2>&1
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

REM --- helpers -------------------------------------------------------------
:need
REM %1 = path from the project root that must exist
if exist "%HERE%\%~1" (
    for %%s in ("%HERE%\%~1") do call :log "      %~1  (%%~zs bytes)"
    exit /b 0
)
call :log "      MISSING: %~1"
set "FAILED=1"
exit /b 0

:add
REM %1 = path from the project root, %2 = destination subfolder (optional)
if not exist "%HERE%\%~1" (
    call :log "      MISSING: %~1"
    set "FAILED=1"
    exit /b 0
)
if "%~2"=="" (
    copy /Y "%HERE%\%~1" "%P%\" >nul 2>&1
) else (
    copy /Y "%HERE%\%~1" "%P%\%~2\" >nul 2>&1
)
if errorlevel 1 (
    call :log "      FAILED to copy %~1"
    set "FAILED=1"
    exit /b 0
)
set /a COUNT+=1
exit /b 0

:makeinstaller
set "ISCC=C:\Program Files\Inno Setup 7\ISCC.exe"
if not exist "!ISCC!" set "ISCC=C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
if exist "!ISCC!" (
    call :log "      !SETUP! missing - compiling installer\GTXBroadcast-cpp.iss"
    "!ISCC!" //Q "%HERE%\installer\GTXBroadcast-cpp.iss" >> "%LOG%" 2>&1
) else (
    call :log "      Inno Setup was not found; no installer to copy"
)
exit /b 0

:prune
REM %1 = quoted path; drop exe/zip files that do not carry this version
echo %~nx1 | findstr /c:"!VER!" >nul
if errorlevel 1 (
    call :log "      removing stale %~nx1"
    del /q "%~1" >nul 2>&1
)
exit /b 0

:bail
call :log "%~1"
if exist "%STAGE%" rd /s /q "%STAGE%" >> "%LOG%" 2>&1
popd
if not defined NOPAUSE pause
endlocal & exit /b 1

:log
for /f "tokens=1-2 delims=:." %%a in ("%TIME: =0%") do set "TS=%%a:%%b"
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0
