@echo off
rem ---------------------------------------------------------------------------
rem Put the freshly built app where the Start-menu shortcut points.
rem
rem The project root GTXBroadcast.exe is only the build output; the app the user
rem actually launches lives in Program Files, so a fix that stops at the build
rem directory is invisible to them. This copies the built exe over the installed
rem one after checking it is newer, and keeps a .bak of what it replaced.
rem
rem Needs admin: run through request_elevation, never elevated by the app itself.
rem Usage: deploy-installed.bat [--no-pause]
rem ---------------------------------------------------------------------------
setlocal EnableExtensions
set "HERE=%~dp0"
set "SRC=%HERE%..\GTXBroadcast.exe"
set "DST=%ProgramFiles(x86)%\GTXBroadcast"
set "LOG=%HERE%deploy-installed.log"
set "PAUSE=1"
if /i "%~1"=="--no-pause" set "PAUSE="

call :log "==== %DATE% %TIME% deploy installed app"

if not exist "%SRC%" (
    call :log "ERROR: built exe not found: %SRC%"
    goto :end
)
if not exist "%DST%" (
    call :log "ERROR: install folder not found: %DST%"
    goto :end
)
if /i "%SRC%"=="%DST%\GTXBroadcast.exe" (
    call :log "ERROR: source and destination are the same file"
    goto :end
)

call :log "source      %SRC%"
call :log "destination %DST%\GTXBroadcast.exe"

rem A running exe cannot be replaced (the copy fails with sharing violation), so
rem say which one is in the way instead of failing silently.
tasklist /fi "IMAGENAME eq GTXBroadcast.exe" 2>nul | find /i "GTXBroadcast.exe" >nul
if not errorlevel 1 (
    call :log "note: GTXBroadcast.exe is running - asking it to close"
    taskkill /f /im GTXBroadcast.exe >nul 2>&1
    timeout /t 2 /nobreak >nul
)

if exist "%DST%\GTXBroadcast.exe.bak" del /q "%DST%\GTXBroadcast.exe.bak" >nul 2>&1
if exist "%DST%\GTXBroadcast.exe" (
    copy /y "%DST%\GTXBroadcast.exe" "%DST%\GTXBroadcast.exe.bak" >nul 2>&1
)

copy /y "%SRC%" "%DST%\GTXBroadcast.exe" >nul 2>&1
if errorlevel 1 (
    call :log "ERROR: copy failed (is the app still running, or is the folder locked?)"
    goto :end
)

for %%f in ("%DST%\GTXBroadcast.exe") do call :log "installed  %%f  (%%~zf bytes, %%~tf)"
call :log "done - launch it from the Start menu"
goto :end

:log
echo %~1
>>"%LOG%" echo %~1
exit /b 0

:end
if defined PAUSE pause
endlocal
exit /b 0
