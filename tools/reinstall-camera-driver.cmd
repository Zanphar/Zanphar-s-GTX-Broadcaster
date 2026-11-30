@echo off
REM ==========================================================================
REM  reinstall-camera-driver.cmd
REM
REM  Force Windows to reinstall the camera driver package, which re-runs the
REM  INF section that registers the device's UMDF companion service. That
REM  companion is what the camera's capture interfaces depend on: when its
REM  registration is missing the interfaces come up Disabled, and the Windows
REM  Camera Frame Server then exits with 0x80070002 ("The system cannot find
REM  the file specified").
REM
REM  Nothing is hardcoded to this machine: the device comes from pnputil's
REM  Camera class and the companion service names come from that device's own
REM  CompanionServiceList, both via camera-probe.ps1 (the same parser the
REM  other repair scripts use).
REM
REM  What it does, step by step (each step is logged):
REM     1  check the prompt is elevated
REM     2  locate the Camera-class device and its declared companions
REM     3  record the state before the reinstall
REM     4  remove the device, so PnP drops it and its driver binding
REM     5  rescan, so Windows installs it again from the driver store
REM     6  record the state after the reinstall
REM     7  verdict: companion service registered, interfaces Enabled
REM
REM  Paths are relative to this file. Log: tools\cam_reinstall.log
REM  Needs an elevated prompt. Pass --no-pause when running unattended.
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

REM --- Everything is addressed relative to this script, so the folder can be
REM     moved or copied without editing anything. -----------------------------
set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
set "LOG=%HERE%\cam_reinstall.log"

REM Scratch files: the parser's table, and a copy of it with the DEV=/COMPANION=
REM header lines stripped (used to print the interface lines verbatim).
set "TBL=%TEMP%\gtx_cam_reinstall.txt"
set "SHOWTMP=%TEMP%\gtx_cam_reinstall_show.txt"

set "DEV="
set "COMPANIONS="
set "IFCOUNT=0"
set "DISABLED=0"
set "NO_PAUSE="
if /i "%~1"=="--no-pause" set "NO_PAUSE=1"

REM A fresh log per run; the header records the invocation.
> "%LOG%" echo ==== reinstall-camera-driver.cmd invoked %DATE% %TIME% ====
call :log "log file : %LOG%"

REM --------------------------------------------------------------------------
call :log "(1/7) checking the prompt is elevated"
fltmc >nul 2>&1
if errorlevel 1 goto :need_admin

REM --------------------------------------------------------------------------
call :log "(2/7) locating the Camera-class device"
call :probe
if not defined DEV goto :no_device
call :log "      device     : !DEV!"
if defined COMPANIONS (call :log "      companions :!COMPANIONS!") else (call :log "      companions : none declared")

REM --------------------------------------------------------------------------
call :log "(3/7) state before the reinstall"
call :countif
set "BEFORE_IF=%IFCOUNT%"
set "BEFORE_DIS=%DISABLED%"
call :report

REM --------------------------------------------------------------------------
call :log "(4/7) removing the device"
pnputil /remove-device "!DEV!" >> "%LOG%" 2>&1
call :log "      pnputil exit=!errorlevel! (0 = removed)"
call :log "      waiting 3 s for PnP to let go of the device"
timeout /t 3 /nobreak >nul

REM --------------------------------------------------------------------------
call :log "(5/7) rescanning so Windows installs it again"
pnputil /scan-devices >> "%LOG%" 2>&1
call :log "      pnputil exit=!errorlevel!"
call :log "      waiting 10 s for the install to settle"
timeout /t 10 /nobreak >nul

REM --------------------------------------------------------------------------
call :log "(6/7) state after the reinstall"
call :probe
call :countif
call :report

REM --------------------------------------------------------------------------
call :log "(7/7) verdict"
call :log "      before: !BEFORE_IF! interfaces, !BEFORE_DIS! disabled"
call :log "      after : !IFCOUNT! interfaces, !DISABLED! disabled"
if defined COMPANIONS goto :check_companions
call :log "      the device declares no companion service, so there is no key to check"

:check_companions
if not defined COMPANIONS goto :verdict_ifaces
for %%c in (!COMPANIONS!) do (
    reg query "HKLM\SYSTEM\CurrentControlSet\Services\%%c" >nul 2>&1
    if errorlevel 1 (
        call :log "      %%c: service key STILL MISSING"
    ) else (
        call :log "      %%c: service key present"
    )
)

:verdict_ifaces
if !IFCOUNT! EQU 0 goto :no_ifaces
if !DISABLED! EQU 0 call :log "      interfaces: all !IFCOUNT! Enabled - camera stack healthy"
if !DISABLED! NEQ 0 call :log "      interfaces: !DISABLED! of !IFCOUNT! still disabled - reinstall did not help"
goto :finish

:no_ifaces
call :log "      the device reported no capture interfaces - check that it is present"

:finish
call :log "      next step if the key is still missing: force-reinstall-camera-driver.cmd"
call :log "done"
if not defined NO_PAUSE pause
endlocal & exit /b 0

REM ==========================================================================
REM  Error paths
REM ==========================================================================
:need_admin
call :log "ERROR: not elevated. Right-click this file and choose"
call :log "       'Run as administrator', then run it again."
if not defined NO_PAUSE pause
endlocal & exit /b 1

:no_device
call :log "ERROR: no Camera-class device found (pnputil /enum-devices /class Camera)."
if not defined NO_PAUSE pause
endlocal & exit /b 1

REM ==========================================================================
REM  Helpers
REM ==========================================================================

:log
REM One timestamped line to console and log file, so both always agree.
REM The text is passed through a variable and echoed with delayed expansion:
REM a device instance id contains '&', and expanding '%~1' straight into echo
REM would make cmd treat the rest of the id as a second command.
call :stamp
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0

:stamp
REM %TIME% is "H:MM:SS.cc" before 10:00 - normalise to HH:MM:SS.
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0

:probe
REM Run the shared parser. Its stdout is a machine-readable table:
REM   DEV=<instance id>
REM   COMPANION=<service>      (zero or more)
REM     <Status>  <kind>  <interface guid>
REM Keep its table on disk so the interface lines can be printed verbatim, and
REM pass the log path so its own steps land in this run's log.
set "DEV="
set "COMPANIONS="
del "%TBL%" >nul 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\camera-probe.ps1" -LogPath "%LOG%" > "%TBL%" 2>nul
if not exist "%TBL%" exit /b 0
for /f "usebackq tokens=1,* delims==" %%a in ("%TBL%") do (
    if /i "%%a"=="DEV" set "DEV=%%b"
    if /i "%%a"=="COMPANION" set "COMPANIONS=!COMPANIONS! %%b"
)
exit /b 0

:countif
REM Count interface lines and how many are not Enabled. The health verdict is
REM derived only from these lines, so listing and verdict cannot disagree.
set "IFCOUNT=0"
set "DISABLED=0"
if not exist "%TBL%" exit /b 0
for /f "tokens=1" %%s in ('findstr /v /b /c:"DEV=" /c:"COMPANION=" "%TBL%" 2^>nul') do (
    set /a IFCOUNT+=1
    if /i not "%%s"=="Enabled" set /a DISABLED+=1
)
exit /b 0

:report
REM Current service, companion and interface state, appended to console+log.
call :log "      Frame Server:"
%SystemRoot%\System32\sc.exe query FrameServer 2>&1 | findstr /C:"STATE" /C:"WIN32_EXIT_CODE" > "%TEMP%\gtx_fs.txt"
for /f "usebackq delims=" %%L in ("%TEMP%\gtx_fs.txt") do call :log "        %%L"
del "%TEMP%\gtx_fs.txt" >nul 2>&1
call :log "      device:"
pnputil /enum-devices /instanceid "!DEV!" 2>&1 | findstr /C:"Status" /C:"Driver Name" > "%TEMP%\gtx_dev.txt"
for /f "usebackq delims=" %%L in ("%TEMP%\gtx_dev.txt") do call :log "        %%L"
del "%TEMP%\gtx_dev.txt" >nul 2>&1
call :log "      interfaces:"
if not exist "%TBL%" exit /b 0
> "%SHOWTMP%" findstr /v /b /c:"DEV=" /c:"COMPANION=" "%TBL%" 2>nul
if not exist "%SHOWTMP%" exit /b 0
for /f "usebackq delims=" %%L in ("%SHOWTMP%") do call :log "        %%L"
del "%SHOWTMP%" >nul 2>&1
exit /b 0
