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
REM    1  read the version from CMakeLists.txt (the one place that owns it),
REM       then write it into the .iss, FILE_ID.DIZ, README-PORTABLE.txt and the
REM       four pages, so only CMakeLists.txt is ever edited by hand
REM    2  check build-cpp\ holds that version - run build.bat first if not
REM    3  sign the five build-cpp binaries when GTX_SIGN_CMD is set, so the
REM       zip and the installer carry the same signed files (dormant when unset)
REM    4  assemble GTXBroadcaster-<ver>-portable\ from 17 named files
REM    5  zip it into website\downloads\GTXBroadcaster-<ver>-portable.zip
REM    6  unpack that zip in %TEMP% and run GTXBroadcast.exe
REM       --vision-selftest from it: a payload that dropped out of the zip
REM       or cannot load fails here by name, not on a downloader's machine
REM    7  run dist.bat, copy its src ZIP beside it
REM    8  copy (or compile) the Inno Setup installer beside them, and fail
REM       when GTX_SIGN_CMD is set but the setup is not validly signed
REM    9  tools\release-page.ps1: SHA256SUMS.txt, sizes, hashes and file
REM       counts in website\download.html and website\index.html
REM
REM  Failures print what went missing and jump to :fail, which ends the script
REM  with exit code 1 before anything on the page is touched. A helper called
REM  with "call" cannot do that: its "exit /b" only returns to the caller, which
REM  is how an earlier version kept going after a missing file.
REM
REM  This file must keep CRLF line endings. With LF only, cmd loses track of
REM  labels and "call :log" starts failing at random lines.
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
call :log "(1/9) version"
for /f "tokens=3" %%v in ('findstr /b /c:"project(GTXBroadcastCXX VERSION" "%HERE%\CMakeLists.txt" 2^>nul') do set "VER=%%v"
if not defined VER (call :log "      ERROR: could not read the version from CMakeLists.txt" & goto :fail)
call :log "      version : !VER!"
set "PORTNAME=GTXBroadcaster-!VER!-portable"
set "SETUP=Setup-GTXBroadcast-CXX-!VER!.exe"

REM --- 1b: the version in every file that names it -------------------------
REM A version bump used to mean hand edits in six files, and a release that
REM failed until they agreed. This writes CMakeLists.txt's number into the
REM installer script, the title line, the portable header and the pages before
REM anything is packaged. Sizes, hashes and file counts stay step 9's job, and
REM the exe resource is filled in by CMake at build time (src/app.rc.in).
call :log "(1b) writing !VER! into the installer, packaging files and pages"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\set-version.ps1" -Version "!VER!" -Root "%HERE%" >> "%LOG%" 2>&1
if errorlevel 1 (call :log "      ERROR: tools\set-version.ps1 failed - see %LOG%" & goto :fail)

REM --- 2: build output -----------------------------------------------------
call :log "(2/9) build output"
for %%p in (GTXBroadcast.exe GTXBroadcast-cli.exe ZanpharVcam.dll ZanpharVcamMF.dll mf_register.exe) do call :need "build-cpp\%%p"
if defined FAILED (call :log "      build output is incomplete - run build.bat first" & goto :fail)
REM The binaries must be the version being packaged, or the download would be
REM named 1.2.2 while carrying 1.2.1 code.
powershell -NoProfile -Command "(Get-Item '%HERE%\build-cpp\GTXBroadcast.exe').VersionInfo.FileVersion" 2>nul | findstr /c:"!VER!.0" >nul
if errorlevel 1 (call :log "      ERROR: build-cpp\GTXBroadcast.exe is not !VER!.0 - rebuild with build.bat" & goto :fail)
call :log "      GTXBroadcast.exe reports !VER!.0"

REM --- 3: sign the binaries the portable zip will carry ----------------------
REM Here, not while compiling the installer: ISCC's signonce flags rewrite
REM build-cpp files during that compile, which happens after the zip is packed,
REM so the zip would carry unsigned copies that no longer match what the
REM installer writes. GTX_SIGN_CMD unset -> nothing to do, an unsigned release.
call :log "(3/9) signing build output"
if not defined GTX_SIGN_CMD (
    call :log "      GTX_SIGN_CMD is not set - unsigned release"
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\sign-payload.ps1" -Files "%HERE%\build-cpp\GTXBroadcast.exe;%HERE%\build-cpp\GTXBroadcast-cli.exe;%HERE%\build-cpp\ZanpharVcam.dll;%HERE%\build-cpp\ZanpharVcamMF.dll;%HERE%\build-cpp\mf_register.exe" >> "%LOG%" 2>&1
    if errorlevel 1 (call :log "      ERROR: signing the build output failed - see %LOG%" & goto :fail)
    call :log "      the five build-cpp binaries are signed"
)

REM --- 4: the portable folder, 17 named files ------------------------------
call :log "(4/9) assembling !PORTNAME!"
if exist "%STAGE%" rd /s /q "%STAGE%" >> "%LOG%" 2>&1
set "P=%STAGE%\!PORTNAME!"
mkdir "%P%\models" 2>nul
mkdir "%P%\docs" 2>nul
if not exist "%P%\docs" (call :log "      ERROR: could not create %STAGE%" & goto :fail)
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
if defined FAILED (call :log "      one or more portable inputs are missing (listed above)" & goto :fail)
call :log "      files staged: !COUNT!"

REM --- 5: the portable zip -------------------------------------------------
call :log "(5/9) compressing"
if exist "%DL%\!PORTNAME!.zip" del /q "%DL%\!PORTNAME!.zip" >nul 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\make-zip.ps1" -Source "%STAGE%" -Destination "%DL%\!PORTNAME!.zip" >> "%LOG%" 2>&1
if not exist "%DL%\!PORTNAME!.zip" (call :log "      ERROR: tools\make-zip.ps1 did not produce !PORTNAME!.zip" & goto :fail)
for %%f in ("%DL%\!PORTNAME!.zip") do call :log "      !PORTNAME!.zip  (%%~zf bytes)"

REM --- 6: the zip that is about to ship actually runs ------------------------
REM Step 4 only proved the files were copied and step 5 that a zip appeared: a
REM zip that lost onnxruntime.dll on the way in would pass both and still be
REM published (check-package.bat cannot see this - it proves the tree's
REM runtime, not the download). So unpack the finished zip and let the app
REM prove the payload from there: --vision-selftest opens onnxruntime.dll and
REM creates an ONNX session for each model, so a file that is missing or
REM cannot load fails here by name.
call :log "(6/9) portable zip payload"
call :zippayload "%DL%\!PORTNAME!.zip"
if defined FAILED (call :log "      the zip does not carry a working vision payload" & goto :fail)

REM --- 7: the source package ----------------------------------------------
call :log "(7/9) source package (dist.bat)"
call "%HERE%\dist.bat" --no-pause >> "%LOG%" 2>&1
if errorlevel 1 (call :log "      ERROR: dist.bat failed - see %HERE%\dist.log" & goto :fail)
if not exist "%HERE%\dist\GTXBroadcaster-!VER!-src.zip" (call :log "      ERROR: dist\GTXBroadcaster-!VER!-src.zip was not produced" & goto :fail)
copy /Y "%HERE%\dist\GTXBroadcaster-!VER!-src.zip" "%DL%\" >nul 2>&1
if errorlevel 1 (call :log "      ERROR: could not copy the src ZIP into website\downloads" & goto :fail)
for %%f in ("%DL%\GTXBroadcaster-!VER!-src.zip") do call :log "      GTXBroadcaster-!VER!-src.zip  (%%~zf bytes)"

REM --- 8: the installer ----------------------------------------------------
call :log "(8/9) installer"
REM Always recompile. An installer left over from an earlier build carries the
REM previous binaries under this version's name - that is how a 1.2.2 setup
REM once shipped with an exe that had no --vision-selftest.
call :makeinstaller
if errorlevel 1 (goto :fail)
if not exist "%HERE%\installer\Output\!SETUP!" (call :log "      ERROR: !SETUP! is not in installer\Output" & goto :fail)
REM An unsigned setup must not reach website\downloads: the page would then
REM publish its hash as if that were the signed article. Unset profile stays
REM unsigned, which is the path this project ships today.
if defined GTX_SIGN_CMD (
    powershell -NoProfile -Command "$s = Get-AuthenticodeSignature '%HERE%\installer\Output\!SETUP!'; if ($s.Status -ne 'Valid') { Write-Output $s.Status; exit 1 }; Write-Output ('signed by ' + $s.SignerCertificate.Subject)" >> "%LOG%" 2>&1
    if errorlevel 1 (call :log "      ERROR: !SETUP! is not validly signed - not publishing it" & goto :fail)
    call :log "      setup signature is valid"
) else (
    call :log "      GTX_SIGN_CMD is not set - unsigned installer"
)
copy /Y "%HERE%\installer\Output\!SETUP!" "%DL%\" >nul 2>&1
if errorlevel 1 (call :log "      ERROR: could not copy !SETUP! into website\downloads" & goto :fail)
for %%f in ("%DL%\!SETUP!") do call :log "      !SETUP!  (%%~zf bytes)"

REM --- 9: hashes, SHA256SUMS.txt and the page -----------------------------
call :log "(9/9) checksums and the download page"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\release-page.ps1" -Downloads "%DL%" -Web "%WEB%" >> "%LOG%" 2>&1
if errorlevel 1 (call :log "      ERROR: tools\release-page.ps1 failed - see %LOG%" & goto :fail)
REM The submission block is written from the files that just landed, so a note
REM never quotes a size or hash typed by hand (they drifted four times today).
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\submission-ids.ps1" -Downloads "%DL%" -Out "%HERE%\release-submission.txt" -Version "!VER!" >> "%LOG%" 2>&1
if errorlevel 1 (call :log "      ERROR: tools\submission-ids.ps1 failed - see %LOG%" & goto :fail)
call :log "      submission block: %HERE%\release-submission.txt"
for /f "delims=" %%l in ('type "%DL%\SHA256SUMS.txt"') do call :log "      %%l"

REM Downloads from another version only confuse a page that links exact names.
for %%f in ("%DL%\*.exe" "%DL%\*.zip") do call :prune "%%f"

call :log "downloads ready in %DL%"
rd /s /q "%STAGE%" >> "%LOG%" 2>&1
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

REM --- failure -------------------------------------------------------------
:fail
if exist "%STAGE%" rd /s /q "%STAGE%" >> "%LOG%" 2>&1
call :log "release did not complete - nothing on the page was changed"
popd
if not defined NOPAUSE pause
endlocal & exit /b 1

:zippayload
REM %1 = the portable zip to prove, %2 = optional log file (a harness run).
REM Unpacks into %TEMP%, checks the four files the vision path needs by name,
REM then runs the app's own loader from the unpacked folder.
if not "%~2"=="" set "LOG=%~2"
set "ZIP=%~1"
set "ZC=%TEMP%\gtx-release-zipcheck"
if exist "%ZC%" rd /s /q "%ZC%" >> "%LOG%" 2>&1
if not exist "%ZIP%" (
    call :log "      FAILED: %~nx1 does not exist"
    set "FAILED=1"
    exit /b 1
)
mkdir "%ZC%" 2>nul
powershell -NoProfile -Command "Expand-Archive -Path '%ZIP%' -DestinationPath '%ZC%' -Force" >> "%LOG%" 2>&1
REM The archive keeps the top folder, so the exe sits one level down.
set "ZD="
for /d %%d in ("%ZC%\*") do if exist "%%~d\GTXBroadcast.exe" set "ZD=%%~d"
if not defined ZD if exist "%ZC%\GTXBroadcast.exe" set "ZD=%ZC%"
if not defined ZD (
    call :log "      FAILED: no GTXBroadcast.exe inside the unpacked zip"
    set "FAILED=1"
    rd /s /q "%ZC%" >> "%LOG%" 2>&1
    exit /b 1
)
REM Each file named before the run, so "missing" is reported even where the app
REM would only mention it in its note.
set "ZBAD="
for %%f in (GTXBroadcast.exe onnxruntime.dll models\person.onnx models\face.onnx) do (
    if exist "!ZD!\%%f" (
        call :log "      %%f is in the zip"
    ) else (
        call :log "      FAILED: %%f is not in the zip"
        set "ZBAD=1"
    )
)
if defined ZBAD (
    set "FAILED=1"
    rd /s /q "%ZC%" >> "%LOG%" 2>&1
    exit /b 1
)
REM /B: a plain start would give the GUI exe a fresh console and the report
REM would come back empty. Exit 0 = both sessions opened, 1 = person
REM segmentation (onnxruntime.dll or models\person.onnx), 2 = models\face.onnx.
set "ZV=%ZC%\vision.txt"
start /wait /b "" "!ZD!\GTXBroadcast.exe" --vision-selftest > "%ZV%" 2>&1
set "VZ=%ERRORLEVEL%"
type "%ZV%" >> "%LOG%" 2>&1
if "%VZ%"=="0" (
    call :log "      the unpacked app loads onnxruntime.dll and both models"
) else (
    if "%VZ%"=="1" call :log "      FAILED: person segmentation cannot run - onnxruntime.dll or models\person.onnx cannot execute"
    if "%VZ%"=="2" call :log "      FAILED: models\face.onnx cannot execute"
    if not "%VZ%"=="1" if not "%VZ%"=="2" call :log "      FAILED: --vision-selftest exited !VZ!"
    set "FAILED=1"
)
rd /s /q "%ZC%" >> "%LOG%" 2>&1
if "%FAILED%"=="1" exit /b 1
exit /b 0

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
    call :log "      compiling installer\GTXBroadcast-cpp.iss"
    REM Delete first: a failed compile must not leave the previous setup for
    REM the exists check in step 6 to accept.
    del /q "%HERE%\installer\Output\!SETUP!" >nul 2>&1
    REM /Q, not //Q: cmd passes the slashes through and ISCC rejects the doubled
    REM form (bash's // -> / conversion is what made it look right there).
    REM Inno records each source file's last-write time in its file table, so a
    REM Setup compiled from copied files differs at the same size. Pin them first:
    REM this is what makes the Setup depend on content alone.
    powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\stamp-files.ps1" -Root "%HERE%" >> "%LOG%" 2>&1
    if errorlevel 1 (call :log "      ERROR: could not pin source timestamps" & exit /b 1)
    REM $p: the SignTool directive in the .iss supplies the command from
    REM GTX_SIGN_CMD, so ISCC gets one argument with no spaces in it and the
    REM command itself never has to be quoted through a batch file.
    "!ISCC!" /Q --no-ide-signtools --signtool=gtxsign=$p "%HERE%\installer\GTXBroadcast-cpp.iss" >> "%LOG%" 2>&1
) else (
    call :log "      Inno Setup was not found; no installer to compile"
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

:log
for /f "tokens=1-2 delims=:." %%a in ("%TIME: =0%") do set "TS=%%a:%%b"
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0
