@echo off
REM ==========================================================================
REM  dist.bat - package the source tree that is actually needed to build the
REM             product: dist\ plus dist\GTXBroadcaster-<version>-src.zip
REM
REM  Only source goes in. Build trees, binary products, capture dumps,
REM  diagnostic logs, the old Python entry points and the third-party
REM  reference JS are left out on purpose, so the package is small and every
REM  file in it has a job:
REM    CMakeLists.txt  the whole build definition
REM    src\            app, CLI, engines, camera DLLs
REM    include\        public headers used by src\ and tests\
REM    tests\          smoke test built by CMake
REM    tools\          every tool CMakeLists builds (+ the .ps1/.cmd helpers
REM                    and the WPR profile they document)
REM    installer\      setup.cpp and the .rc.in/.iss files CMake and Inno use
REM    assets\         app icon, embedded into the exe
REM    third_party\onnxruntime  the C API header gtx_core includes, and its
REM                    LICENSE. The 12 MB runtime DLL is deliberately NOT
REM                    packaged: it is a prebuilt binary, and both the app and
REM                    the installer now build without it. Drop it into
REM                    third_party\onnxruntime\ and the next build embeds it
REM    models\*.onnx    the two Apache-2.0 models ai_vision loads at run time
REM                    (with models\README.md); embedded with the DLL when present
REM    docs\*.md       the guides README links to. Screenshots are deliberately
REM                    not packaged (nothing in the packaged markdown links
REM                    one); step 5b runs tools\check_doc_images.ps1 over the
REM                    result and fails the run if a packaged doc points at an
REM                    image that is not in the package.
REM    README.md, FILE_ID.DIZ
REM
REM  Usage: dist.bat [--no-zip] [--no-pause] [--out=<dir>] [--log=<file>]
REM    --out=<dir>   package into <dir> instead of dist\ (check-package.bat
REM                  uses this to build the package in a scratch folder)
REM    --log=<file>  write this script's log there instead of dist.log
REM  Output: dist\ (recreated each run), dist\GTXBroadcaster-<ver>-src.zip
REM  Log: dist.log
REM  Verify the result with check-package.bat, which packages into a temp
REM  folder and builds it - that is what catches a file this script forgot.
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
pushd "%HERE%" || (echo cannot enter "%HERE%" & exit /b 1)
set "LOG=%HERE%\dist.log"
set "OUT=%HERE%\dist"
set "NOZIP="
set "NOPAUSE="
set "VER="
set "ARG="
REM start undefined: an inherited FAILED (check-package.bat sets one) would
REM make this script fail every run.
set "FAILED="

:parse
if "%~1"=="" goto parsed
set "ARG=%~1"
if /i "!ARG:~0,6!"=="--out=" set "OUT=!ARG:~6!"
if /i "!ARG:~0,6!"=="--log=" set "LOG=!ARG:~6!"
REM cmd splits an unquoted --out=C:\a b at the =, so the value can also
REM arrive as its own argument: accept the two-argument form as well.
if /i "!ARG!"=="--out" (
    set "OUT=%~2"
    shift
    shift
    goto :parse
)
if /i "!ARG!"=="--log" (
    set "LOG=%~2"
    shift
    shift
    goto :parse
)
if /i "!ARG!"=="--no-zip" set "NOZIP=1"
if /i "!ARG!"=="--no-pause" set "NOPAUSE=1"
shift
goto :parse
:parsed
REM --out="C:\some dir" arrives with the quotes still on it; drop them.
for %%a in ("!OUT!") do set "OUT=%%~a"
for %%a in ("!LOG!") do set "LOG=%%~a"
REM A relative --out/--log is taken from this folder, not the caller's cwd.
if not "!OUT:~1,1!"==":" set "OUT=%HERE%\!OUT!"
if not "!LOG:~1,1!"==":" set "LOG=%HERE%\!LOG!"

> "%LOG%" echo ==== dist.bat invoked %DATE% %TIME% ====
call :log "project : %HERE%"
call :log "log file: %LOG%"

REM --- Version from the one place that owns it (CMakeLists.txt). -----------
for /f "tokens=3" %%v in ('findstr /b /c:"project(GTXBroadcastCXX VERSION" "%HERE%\CMakeLists.txt" 2^>nul') do set "VER=%%v"
if not defined VER set "VER=0.0.0"
call :log "version : !VER!"

REM --- 0: start from an empty dist\ so a removed file cannot linger. --------
call :log "(0/6) clearing %OUT%"
if exist "%OUT%" rd /s /q "%OUT%" >> "%LOG%" 2>&1
mkdir "%OUT%" 2>nul
if not exist "%OUT%" (
    call :log "      ERROR: could not create %OUT%"
    goto :fail
)

REM --- 1..5: the source, directory by directory ----------------------------
call :log "(1/6) build definition"
for %%f in (CMakeLists.txt README.md FILE_ID.DIZ) do (
    if exist "%HERE%\%%f" (
        copy /Y "%HERE%\%%f" "%OUT%\" >nul 2>&1
        if errorlevel 1 (call :log "      FAILED: %%f" & set "FAILED=1") else (call :log "      %%f")
    ) else (
        call :log "      missing: %%f"
        set "FAILED=1"
    )
)

call :log "(2/6) source trees"
REM src/include/tests/assets: everything belongs to the build.
for %%d in (src include tests assets) do call :copyall "%%d"
if not exist "%OUT%\include" (
    call :log "      ERROR: include\ was not copied - the build cannot work without it"
    set "FAILED=1"
)

call :log "(2b/6) ONNX header and models"
REM What CMake needs beyond src: gtx_core includes onnxruntime_c_api.h to
REM compile ai_vision.cpp, so the header and its LICENSE travel with the
REM source. The 12 MB onnxruntime.dll does not: it is a prebuilt binary and
REM both the app and the installer build without it (CMakeLists.txt embeds
REM it only when present, setup.cpp treats it as optional).
if not exist "%OUT%\third_party\onnxruntime" mkdir "%OUT%\third_party\onnxruntime" >nul 2>&1
if not exist "%OUT%\models" mkdir "%OUT%\models" >nul 2>&1
for %%f in (third_party\onnxruntime\onnxruntime_c_api.h third_party\onnxruntime\LICENSE models\person.onnx models\face.onnx models\README.md) do (
    copy /Y "%HERE%\%%f" "%OUT%\%%f" >nul 2>&1
    if errorlevel 1 (call :log "      FAILED: %%f" & set "FAILED=1") else (call :log "      %%f")
)
if not exist "%OUT%\third_party\onnxruntime\onnxruntime_c_api.h" (call :log "      ERROR: onnxruntime header missing - ai_vision.cpp cannot compile" & set "FAILED=1")
if not exist "%OUT%\models\person.onnx" (call :log "      ERROR: models missing" & set "FAILED=1")

call :log "(3/6) tools (sources and helper scripts only)"
robocopy "%HERE%\tools" "%OUT%\tools" *.cpp *.h *.def *.ps1 *.cmd *.py *.wprp /NFL /NDL /NJH /NJS /NP >> "%LOG%" 2>&1
REM Counted with plain batch: 'dir | find /c' picks up Git Bash's Unix find
REM when that is on PATH, and '""' makes it scan the whole drive.
set "TOOLCOUNT=0"
if exist "%OUT%\tools" for %%f in ("%OUT%\tools\*") do set /a TOOLCOUNT+=1
if not exist "%OUT%\tools" set "FAILED=1"
call :log "      tools files: !TOOLCOUNT!"

call :log "(4/6) installer sources"
for %%f in (setup.cpp embedded.rc.in setup.rc.in) do (
    if exist "%HERE%\installer\%%f" (
        if not exist "%OUT%\installer\" mkdir "%OUT%\installer" 2>nul
        copy /Y "%HERE%\installer\%%f" "%OUT%\installer\" >nul 2>&1
        call :log "      installer\%%f"
    ) else (
        call :log "      missing: installer\%%f"
        set "FAILED=1"
    )
)
robocopy "%HERE%\installer" "%OUT%\installer" *.iss /NFL /NDL /NJH /NJS /NP >> "%LOG%" 2>&1

call :log "(5/6) docs (markdown only)"
if not exist "%OUT%\docs" mkdir "%OUT%\docs" 2>nul
robocopy "%HERE%\docs" "%OUT%\docs" *.md /NFL /NDL /NJH /NJS /NP >> "%LOG%" 2>&1

REM --- 5b: the package must not hand out dead image links. Packaging markdown
REM         without the screenshots is fine only while no packaged doc links
REM         one, so check the result instead of trusting that. ---
call :log "(5b/6) doc image links"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\check_doc_images.ps1" "%OUT%" >> "%LOG%" 2>&1
if errorlevel 1 (
    call :log "      FAILED: a packaged doc links an image that is not in the package"
    set "FAILED=1"
) else (
    call :log "      every image link in the package resolves"
)

REM --- 6: zip + report -----------------------------------------------------
call :log "(6/6) packaging"
set "ZIP=%OUT%\GTXBroadcaster-!VER!-src.zip"
if defined NOZIP (
    call :log "      --no-zip: leaving the folder only"
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\tools\make-zip.ps1" -Source "%OUT%" -Destination "%ZIP%" >> "%LOG%" 2>&1
    if exist "%ZIP%" (
        for %%s in ("%ZIP%") do call :log "      !VER! archive: %%~nxs  (%%~zs bytes)"
    ) else (
        call :log "      zip failed - the dist\ folder is still complete"
    )
)
set "PKGCOUNT=0"
for /f "delims=" %%c in ('dir /b /s "%OUT%" 2^>nul') do set /a PKGCOUNT+=1
call :log "files package: !PKGCOUNT!"

if defined FAILED goto :fail
call :log "source package ready in %OUT%"
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

:fail
call :log "dist did not complete cleanly - see %LOG%"
popd
if not defined NOPAUSE pause
endlocal & exit /b 1

REM ==========================================================================
REM  Helpers
REM ==========================================================================
:copyall
REM %1 = directory name under the project root. /E keeps subdirectories;
REM robocopy's exit codes 0-7 all mean "copied" (it is not a plain errorlevel).
call :log "      %~1\"
robocopy "%HERE%\%~1" "%OUT%\%~1" /E /NFL /NDL /NJH /NJS /NP >> "%LOG%" 2>&1
if errorlevel 8 (
    call :log "      FAILED: %~1 (robocopy exit !errorlevel!)"
    set "FAILED=1"
)
exit /b 0

:log
call :stamp
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0

:stamp
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0
