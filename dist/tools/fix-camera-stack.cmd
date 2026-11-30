@echo off
REM ==========================================================================
REM  fix-camera-stack.cmd
REM
REM  Repair the Windows camera stack for whatever Camera-class device this
REM  machine has.
REM
REM  Broken state it targets: the camera device shows Started with no problem
REM  code, but all of its capture interfaces are Disabled, so the Windows Camera
REM  Frame Server exits with 0x80070002 ("The system cannot find the file
REM  specified") and every camera open fails with the same code (Media
REM  Foundation activation returns it instantly; DirectShow binds block).
REM  A disable/enable cycle of the devnode leaves that state behind, so this
REM  script never uses one: interfaces switched off during a session only come
REM  back after a restart.
REM
REM  Nothing here is hardcoded: the device comes from pnputil's Camera class,
REM  its driver INF from the device's own driver key, its companion services
REM  from the device's CompanionServiceList, and the interface list from
REM  camera-probe.ps1 (one parser, used for both the listing and the health
REM  check).
REM
REM  Steps run from least to most invasive and the script STOPS at the first one
REM  that leaves the camera healthy. Health means the camera's own interfaces
REM  are Enabled, NOT that the Frame Server is loaded: the service is
REM  demand-start and unloads when idle, so a healthy machine usually shows it
REM  STOPPED. Its state is only used to decide whether starting it is worth
REM  trying.
REM
REM  What it does, step by step (each step is logged):
REM     -  report the current camera, service, companion and interface state
REM     0  back up the Frame Server settings to tools\camera-fix-backup.reg
REM     1  start the Frame Server on its own
REM     2  restart the camera device (same as unplug/replug, but without the
REM        disable/enable pair that leaves its interfaces off until reboot)
REM     3  clear the cached sensor-group census
REM     4  reinstall the camera device from its INF
REM     5  add the driver package explicitly and restart the device
REM
REM  Log: tools\fix-camera-stack.log
REM  Needs an elevated prompt. Pass --no-pause when running unattended.
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

REM --- Relative to this file. -------------------------------------------------
set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
set "LOG=%HERE%\fix-camera-stack.log"
set "TBL=%TEMP%\gtx_camera_interfaces.txt"
set "SHOWTMP=%TEMP%\gtx_camera_show.txt"
set "BACKUP=%HERE%\camera-fix-backup.reg"

set "DEV="
set "COMPANIONS="
set "IFCOUNT=0"
set "DISABLED=0"
set "FIXED=0"
set "PROBE_ERR=0"
set "NO_PAUSE="
if /i "%~1"=="--no-pause" set "NO_PAUSE=1"

> "%LOG%" echo ==== fix-camera-stack.cmd invoked %DATE% %TIME% ====
call :log "log file : %LOG%"

REM --- Identify the camera and report where it stands before changing anything.
call :probe
if not defined DEV goto :no_device
call :findinf
call :status

call :log "checking for an elevated prompt"
fltmc >nul 2>&1
if errorlevel 1 goto :need_admin

if "!FIXED!"=="1" goto :already_ok

REM --- 0: the Frame Server settings are edited by steps 3, so back them up. ---
call :log "(0/5) backing up the Frame Server settings to %BACKUP%"
reg export "HKLM\SOFTWARE\Microsoft\Windows Media Foundation\FrameServer" "%BACKUP%" /y >> "%LOG%" 2>&1
if errorlevel 1 call :log "      backup failed - continuing anyway"
if not errorlevel 1 call :log "      wrote %BACKUP%"

REM --- 1: cheapest possible repair. -----------------------------------------
call :log "(1/5) starting the service on its own"
call :startservice
call :check
if "!FIXED!"=="1" goto :fixed

REM --- 2: same effect as unplugging and replugging the camera. --------------
REM A disable/enable pair is NOT used here: on Windows 11 the device comes
REM back Started with no problem code, but its capture and video-camera
REM interfaces stay Disabled for the rest of the boot - which is exactly the
REM state that makes the Frame Server exit with 0x80070002 (it opens the
REM video-camera interface and the symbolic link does not exist). A restart
REM re-reads the devnode without ever switching the interfaces off.
call :log "(2/5) re-enumerating the camera"
pnputil /restart-device "!DEV!" >> "%LOG%" 2>&1
call :log "      restart exit=!errorlevel!"
timeout /t 6 /nobreak >nul
call :startservice
call :check
if "!FIXED!"=="1" goto :fixed

REM --- 3: the sensor-group census is a cache; a stale one keeps interfaces off.
call :log "(3/5) clearing the cached sensor-group census"
reg delete "HKLM\SOFTWARE\Microsoft\Windows Media Foundation\FrameServer\SensorGroups" /f >> "%LOG%" 2>&1
call :log "      reg delete exit=!errorlevel! (1 = nothing cached)"
call :startservice
call :check
if "!FIXED!"=="1" goto :fixed

REM --- 4: full device reinstall through PnP. --------------------------------
call :log "(4/5) reinstalling the camera device"
pnputil /remove-device "!DEV!" >> "%LOG%" 2>&1
call :log "      remove exit=!errorlevel!"
timeout /t 4 /nobreak >nul
pnputil /scan-devices >> "%LOG%" 2>&1
call :log "      scan exit=!errorlevel!"
timeout /t 10 /nobreak >nul
call :startservice
call :check
if "!FIXED!"=="1" goto :fixed

REM --- 5: last resort before a Windows repair. ------------------------------
call :log "(5/5) installing the driver package and restarting the device"
if not defined INF goto :no_inf
pnputil /add-driver "!INF!" /install >> "%LOG%" 2>&1
call :log "      add-driver exit=!errorlevel!"
pnputil /restart-device "!DEV!" >> "%LOG%" 2>&1
call :log "      restart exit=!errorlevel!"
timeout /t 8 /nobreak >nul
call :startservice
call :check
if "!FIXED!"=="1" goto :fixed

call :log "no step fixed it"
call :log "  declared companion services:!COMPANIONS!"
if !DISABLED! GTR 0 goto :ifaces_off
call :log "A declared companion service is still not installed, so the camera's"
call :log "interfaces stay Disabled and the Frame Server keeps failing. PnP reports"
call :log "the driver as up-to-date and never runs the INF section that registers it."
call :log "Next steps:"
call :log "  Settings > System > Recovery > Fix problems using Windows Update"
call :log "  or Device Manager > the camera > Update driver > Browse and pick its INF"
goto :end

:ifaces_off
REM Interfaces switched off during this session cannot be turned back on from
REM here: the state is kept until the next start, which is why only a restart
REM clears it. Say so plainly instead of sending the user in circles.
call :log "!DISABLED! of !IFCOUNT! interfaces are switched OFF for this boot."
call :log "Windows keeps that state until the next start, so it cannot be cleared"
call :log "from a running session: RESTART WINDOWS. The camera and the Frame Server"
call :log "come back healthy on the next boot, and this script no longer causes it"
call :log "(step 2 restarts the device instead of disabling it)."
call :log "If they are still off after a restart, run this script again on the clean"
call :log "boot, or repair Windows:"
call :log "  Settings > System > Recovery > Fix problems using Windows Update"
goto :end

:no_inf
call :log "  skipped: no INF for this device in the driver store"
goto :end

:already_ok
call :log "nothing to do: the camera stack is already healthy"

:fixed
if "!FIXED!"=="1" call :log "fixed at the step above"

:end
call :status
call :log "done"
if not defined NO_PAUSE pause
endlocal & exit /b 0

REM ==========================================================================
REM  Error paths
REM ==========================================================================
:no_device
if "!PROBE_ERR!"=="3" (
    call :log "no Camera-class device found - nothing to repair"
) else (
    call :log "could not read the camera state (parser exit !PROBE_ERR!)"
)
if not defined NO_PAUSE pause
endlocal & exit /b 1

:need_admin
call :log "ERROR: not elevated. Right-click this file and choose"
call :log "       'Run as administrator', then run it again."
if not defined NO_PAUSE pause
endlocal & exit /b 1

REM ==========================================================================
REM  Helpers
REM ==========================================================================

:log
REM One timestamped line to console and log file. The text goes through a
REM variable and is echoed with delayed expansion, because a device instance
REM id contains '&' and '%~1' expanded straight into echo would split the line
REM into a second command.
call :stamp
set "LINETEXT=%~1"
echo [%TS%] !LINETEXT!
>>"%LOG%" echo [%TS%] !LINETEXT!
exit /b 0

:stamp
REM %TIME% is "H:MM:SS.cc" before 10:00 - normalise to HH:MM:SS so log lines
REM from different runs line up.
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0

:probe
REM Run the shared parser and keep its table. Its stdout is a machine-readable
REM stream (DEV=, COMPANION=, then one line per interface), so nothing pretty
REM may be printed to it; the parser's own steps go to this run's log through
REM -LogPath. The exit code is captured immediately, before anything else can
REM overwrite ERRORLEVEL.
set "DEV="
set "COMPANIONS="
del "%TBL%" >nul 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%\camera-probe.ps1" -LogPath "%LOG%" > "%TBL%" 2>nul
set "PROBE_ERR=!errorlevel!"
if not exist "%TBL%" exit /b 0
for /f "usebackq tokens=1,* delims==" %%a in ("%TBL%") do (
    if /i "%%a"=="DEV" set "DEV=%%b"
    if /i "%%a"=="COMPANION" set "COMPANIONS=!COMPANIONS! %%b"
)
exit /b 0

:show
REM The parser's interface lines only (header lines dropped), verbatim.
if not exist "%TBL%" exit /b 0
> "%SHOWTMP%" findstr /v /b /c:"DEV=" /c:"COMPANION=" "%TBL%" 2>nul
if not exist "%SHOWTMP%" exit /b 0
for /f "usebackq delims=" %%L in ("%SHOWTMP%") do call :log "  %%L"
del "%SHOWTMP%" >nul 2>&1
exit /b 0

:count
REM IFCOUNT/DISABLED straight from those same lines - no second parser, so the
REM listing and the verdict cannot disagree.
set "IFCOUNT=0"
set "DISABLED=0"
if not exist "%TBL%" exit /b 0
for /f "tokens=1" %%s in ('findstr /v /b /c:"DEV=" /c:"COMPANION=" "%TBL%" 2^>nul') do (
    set /a IFCOUNT+=1
    if /i not "%%s"=="Enabled" set /a DISABLED+=1
)
exit /b 0

:isfixed
REM Healthy means every interface the device exposes is Enabled.
set "FIXED=0"
call :count
if !IFCOUNT! gtr 0 if !DISABLED!==0 set "FIXED=1"
exit /b 0

:status
REM Current service, companion and interface state, plus the verdict.
call :log "camera : !DEV!"
if defined INF (call :log "INF    : !INF!") else (call :log "INF    : not found")
call :log "Frame Server:"
sc.exe query FrameServer 2>&1 | findstr /C:"STATE" /C:"WIN32_EXIT_CODE" > "%SHOWTMP%"
for /f "usebackq delims=" %%L in ("%SHOWTMP%") do call :log "  %%L"
del "%SHOWTMP%" >nul 2>&1
call :log "companion services:"
if not defined COMPANIONS call :log "  none declared"
if defined COMPANIONS for %%c in (!COMPANIONS!) do call :one_companion %%c
call :log "interfaces:"
call :show
call :isfixed
call :log "  !IFCOUNT! interfaces, !DISABLED! disabled, healthy: !FIXED!"
exit /b 0

:one_companion
REM %1 = service name. Missing is reported, not fatal: the caller decides.
sc.exe query %1 2>&1 | findstr /C:"STATE" > "%SHOWTMP%.c"
if not errorlevel 1 goto :companion_state
call :log "  %1: not installed"
exit /b 0

:companion_state
for /f "usebackq delims=" %%L in ("%SHOWTMP%.c") do call :log "  %1 %%L"
del "%SHOWTMP%.c" >nul 2>&1
exit /b 0

:check
REM Re-read the machine after a step, then report it.
call :probe
call :status
exit /b 0

:startservice
REM Start the Frame Server only when that is worth trying: it is demand-start
REM and unloads when idle, so "not running" is normal on a healthy machine.
sc.exe query FrameServer 2>nul | findstr /C:"RUNNING" >nul
if not errorlevel 1 (
    call :log "  Frame Server already running - not starting it"
    exit /b 0
)
call :log "  starting the Frame Server"
sc.exe start FrameServer >> "%LOG%" 2>&1
call :log "  sc start exit=!errorlevel!"
timeout /t 3 /nobreak >nul
exit /b 0

:findinf
REM Locate this device's INF in the driver store from its own driver key - no
REM hardcoded package name or hash.
set "INF="
set "DRVKEY="
set "INFPATH="
set "INFNAME="
for /f "tokens=3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Enum\!DEV!" /v Driver 2^>nul ^| findstr /i "REG_SZ"') do set "DRVKEY=%%a"
if not defined DRVKEY exit /b 0
for /f "tokens=3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Class\!DRVKEY!" /v InfPath 2^>nul ^| findstr /i "REG_SZ"') do set "INFPATH=%%a"
if not defined INFPATH exit /b 0
for %%i in ("!INFPATH!") do set "INFNAME=%%~ni"
for /d %%d in ("%SystemRoot%\System32\DriverStore\FileRepository\!INFNAME!.inf_*") do (
    if exist "%%~fd\!INFNAME!.inf" set "INF=%%~fd\!INFNAME!.inf"
)
exit /b 0
