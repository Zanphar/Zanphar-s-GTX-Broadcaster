@echo off
REM ==========================================================================
REM  clean.bat - remove everything in this project that is generated or is a
REM              left-over from debugging. Source is never touched.
REM
REM  What goes:
REM    1  build trees            build-cpp\, installer\build\, installer\dist\,
REM                              installer\Output\
REM    2  products in the root   the .exe/.dll build.bat copies here
REM    3  source package         dist\  (regenerate with dist.bat)
REM    4  build/session logs     build.log, dist.log, release.log
REM    5  capture dumps          tools\*.etl, *.pml, *.csv, Procmon downloads,
REM                              tools\*.log, the Frame Server registry backup
REM    6  stray root leftovers   summary.txt, publish-result.txt, _repair.log,
REM                              gtx.log, camtrace3.bat and the three empty
REM                              files a mis-redirected command created
REM                              (fixed, service, webcam)
REM
REM  Everything above can be regenerated: build.bat, dist.bat and the
REM  tools\*.cmd repair scripts. Nothing listed is source, documentation or a
REM  script.
REM
REM  Usage: clean.bat [--yes] [--dry-run] [--no-pause]
REM    --yes      do not ask for confirmation
REM    --dry-run  only list what would be removed
REM  Log: clean.log
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
pushd "%HERE%" || (echo cannot enter "%HERE%" & exit /b 1)
set "LOG=%HERE%\clean.log"
set "YES="
set "DRY="
set "NOPAUSE="
set "DIRS=0"
set "FILES=0"
set "FAILED=0"

:parse
if "%~1"=="" goto parsed
if /i "%~1"=="--yes" set "YES=1"
if /i "%~1"=="--dry-run" set "DRY=1"
if /i "%~1"=="--no-pause" set "NOPAUSE=1"
shift
goto :parse
:parsed

if defined YES if defined DRY (echo --yes and --dry-run contradict each other & exit /b 1)

> "%LOG%" echo ==== clean.bat invoked %DATE% %TIME% ====
call :log "project : %HERE%"
call :log "log file: %LOG%"
if defined DRY call :log "DRY RUN - nothing will be deleted"
if not defined DRY if not defined YES (
    echo.
    echo This removes build output, the dist package and the capture dumps
    echo listed below. Source files are never touched.
    choice /c YN /m "Continue"
    if errorlevel 2 (
        call :log "cancelled"
        popd
        if not defined NOPAUSE pause
        endlocal & exit /b 1
    )
)

REM --- 1: build trees -------------------------------------------------------
call :log "(1/6) build trees"
for %%d in ("build-cpp" "installer\build" "installer\dist" "installer\Output") do call :rmdir %%d

REM --- 2: products copied into the root by build.bat ------------------------
call :log "(2/6) products in the project root"
for %%f in (GTXBroadcast.exe GTXBroadcast-cli.exe ZanpharSetup.exe ZanpharVcam.dll ZanpharVcamMF.dll) do call :rmfile "%%f"

REM --- 3: the source package ------------------------------------------------
call :log "(3/6) source package"
call :rmdir "dist"

REM --- 4: logs written by these scripts -------------------------------------
call :log "(4/6) build logs"
for %%f in (build.log dist.log check-package.log release.log) do call :rmfile "%%f"

REM --- 5: capture dumps and session logs under tools\ -----------------------
call :log "(5/6) capture dumps and logs in tools\"
for %%f in ("tools\*.etl" "tools\*.pml" "tools\*.csv" "tools\Procmon.exe" "tools\Procmon64a.exe" "tools\ProcessMonitor.zip" "tools\*.log" "tools\camera-fix-backup.reg") do call :rmfiles "%%f"

REM --- 6: stray leftovers in the root --------------------------------------
call :log "(6/6) stray leftovers in the root"
for %%f in (summary.txt publish-result.txt _repair.log gtx.log camtrace3.bat fixed service webcam) do call :rmfile "%%f"

if defined DRY goto :summary_dry
call :log "removed: !DIRS! folder(s), !FILES! file(s)"
goto :summary_done
:summary_dry
call :log "would remove: !DIRS! folder(s), !FILES! file(s)"
:summary_done
if not "!FAILED!"=="0" (
    call :log "!FAILED! item(s) could not be removed - close the app, then run clean.bat again"
    popd
    if not defined NOPAUSE pause
    endlocal & exit /b 1
)
call :log "clean"
call :log "rebuild with build.bat, repackage with dist.bat"
popd
if not defined NOPAUSE pause
endlocal & exit /b 0

REM ==========================================================================
REM  Helpers
REM ==========================================================================

:rmdir
REM %1 = folder (quotes already stripped). Missing is not an error: a clean
REM tree is the goal, not a fixed list of deletions.
if not exist "%~1" (
    call :log "      absent : %~1\"
    exit /b 0
)
if not defined DRY goto :rmdir_now
REM Counted with plain batch: 'dir | find /c' picks up Git Bash's Unix find
REM when that is on PATH, and '""' makes it scan the whole drive.
set "N=0"
for /f "delims=" %%c in ('dir /b /s "%~1" 2^>nul') do set /a N+=1
call :log "      would remove %~1\  (!N! files)"
set /a DIRS+=1
exit /b 0

:rmdir_now
rd /s /q "%~1" >> "%LOG%" 2>&1
if exist "%~1" (
    call :log "      FAILED : %~1\"
    set /a FAILED+=1
) else (
    call :log "      removed: %~1\"
    set /a DIRS+=1
)
exit /b 0

:rmfile
REM %1 = single file, relative to the project root.
if not exist "%~1" exit /b 0
if defined DRY (
    call :log "      would remove %~1"
    set /a FILES+=1
    exit /b 0
)
del /f /q "%~1" >> "%LOG%" 2>&1
if exist "%~1" (
    call :log "      FAILED : %~1 (in use?)"
    set /a FAILED+=1
) else (
    call :log "      removed: %~1"
    set /a FILES+=1
)
exit /b 0

:rmfiles
REM %1 = wildcard pattern; expands to nothing when no file matches.
set "MATCHED=0"
for %%f in ("%~1") do (
    set "MATCHED=1"
    call :rmfile "%%~f"
)
if "!MATCHED!"=="0" exit /b 0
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
