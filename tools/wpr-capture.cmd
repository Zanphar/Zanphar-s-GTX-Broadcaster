@echo off
REM ==========================================================================
REM  wpr-capture.cmd - one-shot WPR capture of a single Frame Server start.
REM
REM  Replaces the three near-identical scripts used earlier
REM  (wpr-capture-frameserver.cmd, ...-start.cmd, ...-objects.cmd). They only
REM  differed in which profile they loaded and what triggered the start; the
REM  profile is now a single union profile (wpr-frameserver.wprp), so the mode
REM  switch below only decides the trigger.
REM
REM  Usage (from an ELEVATED prompt - WPR needs admin):
REM
REM     wpr-capture.cmd camera     trace the Windows Camera app triggering it
REM     wpr-capture.cmd service    trace a bare "sc start FrameServer"
REM     wpr-capture.cmd /help      show usage
REM
REM  What it does, step by step (each step is logged):
REM     1  check the prompt is elevated
REM     2  cancel any leftover WPR session
REM     3  verify the profile and pick the output ETL
REM     4  start the FrameServer trace in file mode
REM     5  let the session settle
REM     6  trigger the Frame Server start (camera app or service start)
REM     7  record the service state and close whatever was launched
REM     8  stop the trace and report the ETL size
REM
REM  Output:
REM     tools\frameserver-<mode>.etl   the trace
REM     tools\wpr-capture.log          timestamped log of every step above
REM
REM  Decoding the ETL afterwards (no admin needed), from the repo root:
REM     tracerpt tools\frameserver-service.etl -o tools\fs.xml -of XML -y
REM     python tools\xml-pid-filter.py tools\fs.xml <pid> tools\fs-pid.txt
REM     python tools\wpr-frame-events.py tools\fs.xml camera
REM  The XML dump of a registry+FileIO trace is several GB - delete it after
REM  filtering.
REM ==========================================================================

setlocal EnableExtensions

REM --- Resolve paths relative to this script, so the folder can move. --------
set "TOOLS=%~dp0"
if "%TOOLS:~-1%"=="\" set "TOOLS=%TOOLS:~0,-1%"
set "PROFILE=%TOOLS%\wpr-frameserver.wprp"
set "LOGFILE=%TOOLS%\wpr-capture.log"

REM --- How long to record after the trigger, in seconds. The failing service
REM     start lasts under 100 ms; the waits exist to catch the client-side
REM     error event and any retry, not because the start is slow. ------------
set "CAMERA_WAIT=18"
set "SERVICE_WAIT=6"

set "MODE=%~1"

REM --- Argument handling, before anything is written to disk. ---------------
if "%MODE%"=="" goto :usage
if /i "%MODE%"=="/help" goto :usage
if /i "%MODE%"=="-h" goto :usage
if /i "%MODE%"=="/?" goto :usage
if /i "%MODE%"=="camera" goto :mode_ok
if /i "%MODE%"=="service" goto :mode_ok
echo ERROR: unknown mode "%MODE%". Use "camera", "service" or /help.
goto :fail_early

:mode_ok
REM One ETL name per mode, so a camera run and a service run never overwrite
REM each other and stay comparable.
set "ETL=%TOOLS%\frameserver-%MODE%.etl"

REM Fresh log for every run; the header records the invocation.
> "%LOGFILE%" echo ==== wpr-capture.cmd mode=%MODE% invoked %DATE% %TIME% ====
call :log "mode      : %MODE%"
call :log "profile   : %PROFILE%"
call :log "output    : %ETL%"
call :log "log       : %LOGFILE%"

call :log "(1/8) checking the prompt is elevated"
fltmc >nul 2>&1
if errorlevel 1 goto :need_admin
call :log "      elevated: yes"

call :log "(2/8) cancelling any leftover WPR session"
wpr.exe -cancel >> "%LOGFILE%" 2>&1
REM Exit code 1 here just means no session was running - not an error.
call :log "      wpr -cancel exit=%ERRORLEVEL% (1 = nothing was running)"

call :log "(3/8) verifying the profile file"
if not exist "%PROFILE%" goto :no_profile
call :log "      found: %PROFILE%"

call :log "(4/8) starting the trace (profile FrameServer, file mode)"
wpr.exe -start "%PROFILE%!FrameServer" -filemode >> "%LOGFILE%" 2>&1
set "WSTART=%ERRORLEVEL%"
call :log "      wpr -start exit=%WSTART%"
if not "%WSTART%"=="0" goto :start_failed

call :log "(5/8) letting the session settle for 2 s"
timeout /t 2 /nobreak >nul

call :log "(6/8) triggering the Frame Server start"
if /i "%MODE%"=="camera" goto :trigger_camera

REM --- service mode: ask the SCM to start FrameServer with no client app, so
REM     the trace contains only the service's own startup. -------------------
call :log "      trigger: sc start FrameServer (no client app involved)"
sc.exe start FrameServer >> "%LOGFILE%" 2>&1
call :log "      sc start exit=%ERRORLEVEL%"
call :log "      waiting %SERVICE_WAIT% s for the service to settle"
timeout /t %SERVICE_WAIT% /nobreak >nul
goto :record_state

:trigger_camera
REM --- camera mode: the app is the trigger; it enumerates cameras, creates a
REM     capture engine and receives the failure asynchronously. -------------
call :log "      trigger: launching the Windows Camera app"
start "" explorer.exe "shell:appsFolder\Microsoft.WindowsCamera_8wekyb3d8bbwe!App"
call :log "      waiting %CAMERA_WAIT% s for the app to start and enumerate"
timeout /t %CAMERA_WAIT% /nobreak >nul

:record_state
call :log "(7/8) recording FrameServer state"
sc.exe query FrameServer >> "%LOGFILE%" 2>&1
if /i not "%MODE%"=="camera" goto :stop_trace

REM The app hangs when the Frame Server is broken; close it so the next run
REM starts from a clean state, then give it a moment to actually go away.
call :log "      closing the Camera app"
taskkill /IM WindowsCamera.exe /F >> "%LOGFILE%" 2>&1
call :log "      taskkill exit=%ERRORLEVEL% (128 = it was not running)"
timeout /t 2 /nobreak >nul

:stop_trace
call :log "(8/8) stopping the trace"
wpr.exe -stop "%ETL%" >> "%LOGFILE%" 2>&1
set "WSTOP=%ERRORLEVEL%"
call :log "      wpr -stop exit=%WSTOP%"
if not exist "%ETL%" goto :no_etl
for %%F in ("%ETL%") do call :log "      etl size = %%~zF bytes"

call :log "done - trace is in %ETL%"
REM Single quotes, not \": cmd has no backslash escape, so an embedded " would
REM end the argument early and truncate the line in the log.
call :log "decode with: tracerpt '%ETL%' -o '%TOOLS%\fs.xml' -of XML -y"
call :log "then filter: python tools\xml-pid-filter.py tools\fs.xml PID tools\fs-pid.txt"
echo.
echo Trace complete: %ETL%
echo Log:            %LOGFILE%
endlocal & exit /b 0

REM ==========================================================================
REM  Error paths
REM ==========================================================================
:need_admin
call :log "ERROR: not elevated. Right-click Command Prompt and choose"
call :log "       'Run as administrator', then run this script again."
endlocal & exit /b 1

:no_profile
call :log "ERROR: profile not found: %PROFILE%"
endlocal & exit /b 1

:start_failed
call :log "ERROR: wpr could not start the trace (exit=%WSTART%)."
call :log "       Typical causes: invalid keyword in the profile, or another"
call :log "       profiler session holding the buffers."
endlocal & exit /b 1

:no_etl
call :log "ERROR: wpr reported success but %ETL% does not exist."
endlocal & exit /b 1

:fail_early
endlocal & exit /b 1

:usage
echo.
echo wpr-capture.cmd - capture one Frame Server start with WPR
echo.
echo   wpr-capture.cmd camera     the Windows Camera app triggers the start
echo   wpr-capture.cmd service    "sc start FrameServer", no client app
echo   wpr-capture.cmd /help      this text
echo.
echo Needs an elevated prompt. Writes tools\frameserver-^<mode^>.etl and
echo tools\wpr-capture.log. Profile: tools\wpr-frameserver.wprp (FrameServer).
echo.
endlocal & exit /b 0

REM ==========================================================================
REM  Helpers
REM ==========================================================================

:log
REM Print one timestamped line to the console and append it to the log, so the
REM on-screen output and the file always agree. Call with a quoted string.
call :stamp
echo [%TS%] %~1
>>"%LOGFILE%" echo [%TS%] %~1
exit /b 0

:stamp
REM %TIME% is "H:MM:SS.cc" before 10:00 (leading space) - normalise to
REM HH:MM:SS so log lines line up.
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0
