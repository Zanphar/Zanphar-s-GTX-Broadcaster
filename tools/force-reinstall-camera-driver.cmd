@echo off
REM ==========================================================================
REM  force-reinstall-camera-driver.cmd
REM
REM  PnP answers "driver package is up-to-date" for a camera whose companion
REM  service is missing, so the INF section that registers that service never
REM  runs again. This script forces a real reinstall: back the package up,
REM  delete it from the driver store together with the device installation,
REM  rescan so Windows installs it again, and - if the service is still
REM  missing - add the backed-up package back and install it explicitly.
REM
REM  Everything is discovered at runtime through camera-probe.ps1: the device
REM  instance id, its INF (from the device's own driver key), the package
REM  folder in the driver store, and the companion services the device
REM  declares. No package name, hash, service name or absolute path is baked
REM  in here.
REM
REM  What it does, step by step (each step is logged):
REM     1  check the prompt is elevated
REM     2  discover device, INF and driver-store package
REM     3  back the package up to tools\driver-backup
REM     4  delete the package from the store (uninstall + force)
REM     5  rescan, so Windows installs the camera again
REM     6  check the device and companion services
REM     7  re-add the backed-up package if a service is still missing
REM     8  start the Frame Server and list the camera's interfaces
REM
REM  Log: tools\cam_force_reinstall.log
REM  Needs an elevated prompt. Pass --no-pause when running unattended.
REM ==========================================================================

setlocal EnableExtensions EnableDelayedExpansion

REM --- Relative to this file. -------------------------------------------------
set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
set "LOG=%HERE%\cam_force_reinstall.log"
set "BAK=%HERE%\driver-backup"
set "TBL=%TEMP%\gtx_cam_interfaces.txt"
set "TMP=%TEMP%\gtx_cam_force.txt"

set "DEV="
set "INF="
set "INFDIR="
set "INFNAME="
set "COMPANIONS="
set "NO_PAUSE="
if /i "%~1"=="--no-pause" set "NO_PAUSE=1"

> "%LOG%" echo ==== force-reinstall-camera-driver.cmd invoked %DATE% %TIME% ====
call :log "log file : %LOG%"
call :log "backup   : %BAK%"

REM --------------------------------------------------------------------------
call :log "(1/8) checking the prompt is elevated"
fltmc >nul 2>&1
if errorlevel 1 goto :need_admin

REM --------------------------------------------------------------------------
call :log "(2/8) discovering the device, its INF and its driver-store package"
call :probe
if not defined DEV goto :no_device
call :findinf
if not defined INFNAME goto :no_inf
call :log "      device     : !DEV!"
call :log "      package    : !INFNAME!.inf"
if defined INFDIR (call :log "      store dir  : !INFDIR!") else (call :log "      store dir  : not found")
if defined COMPANIONS (call :log "      companions :!COMPANIONS!") else (call :log "      companions : none declared")
if defined INFDIR goto :step_backup
call :log "      no store folder to back up - continuing with a plain delete"

REM --------------------------------------------------------------------------
:step_backup
call :log "(3/8) backing the package up to %BAK%"
if not exist "%BAK%" mkdir "%BAK%" >nul 2>&1
if defined INFDIR copy /y "!INFDIR!\*.*" "%BAK%\" >> "%LOG%" 2>&1
call :log "      copy exit=!errorlevel! (1 = nothing to copy)"

REM --------------------------------------------------------------------------
call :log "(4/8) deleting the package from the driver store"
pnputil /delete-driver "!INFNAME!.inf" /uninstall /force >> "%LOG%" 2>&1
call :log "      pnputil exit=!errorlevel! (negative values are HRESULTs)"
call :log "      waiting 3 s for PnP to release the package"
timeout /t 3 /nobreak >nul

REM --------------------------------------------------------------------------
call :log "(5/8) rescanning so Windows installs the camera again"
pnputil /scan-devices >> "%LOG%" 2>&1
call :log "      pnputil exit=!errorlevel!"
call :log "      waiting 12 s for the install to settle"
timeout /t 12 /nobreak >nul

REM --------------------------------------------------------------------------
call :log "(6/8) device and companion services after the rescan"
call :report_devices
call :report_companions

REM --------------------------------------------------------------------------
call :log "(7/8) re-adding the backed-up package if a service is still missing"
call :missing_companion
if not defined MISSING goto :nothing_to_add
if not exist "%BAK%\!INFNAME!.inf" goto :no_backup_package
call :log "      adding %BAK%\!INFNAME!.inf"
pnputil /add-driver "%BAK%\!INFNAME!.inf" /install >> "%LOG%" 2>&1
call :log "      pnputil exit=!errorlevel!"
call :log "      waiting 10 s, then restarting the device"
timeout /t 10 /nobreak >nul
pnputil /restart-device "!DEV!" >> "%LOG%" 2>&1
call :log "      restart exit=!errorlevel!"
timeout /t 8 /nobreak >nul
goto :after_add

:no_backup_package
call :log "      no backed-up package to add - skipping"

:nothing_to_add
call :log "      every declared companion service is registered - nothing to add"

:after_add
call :report_companions

REM --------------------------------------------------------------------------
call :log "(8/8) starting the Frame Server and listing the camera's interfaces"
sc.exe query FrameServer 2>&1 | findstr /C:"RUNNING" >nul
if not errorlevel 1 goto :fs_running
call :log "      Frame Server not running - starting it"
sc.exe start FrameServer >> "%LOG%" 2>&1
call :log "      sc start exit=!errorlevel!"
call :log "      waiting 6 s"
timeout /t 6 /nobreak >nul
goto :fs_state

:fs_running
call :log "      Frame Server already running"

:fs_state
sc.exe query FrameServer 2>&1 | findstr /C:"STATE" /C:"WIN32_EXIT_CODE" > "%TMP%"
for /f "usebackq delims=" %%L in ("%TMP%") do call :log "        %%L"
del "%TMP%" >nul 2>&1

call :log "      interfaces reported by the device:"
call :probe
call :show_interfaces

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
call :log "ERROR: no Camera-class device found."
if not defined NO_PAUSE pause
endlocal & exit /b 1

:no_inf
call :log "ERROR: could not determine the device's INF"
call :log "       (read from Enum\%%DEV%% Driver, then Control\Class InfPath)."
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
set "TS=%TIME: =0%"
set "TS=%TS:~0,8%"
exit /b 0

:probe
REM Shared parser (camera-probe.ps1): DEV= and COMPANION= header lines plus one
REM line per interface. Its stdout stays machine-readable; its own steps go to
REM this run's log through -LogPath.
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

:findinf
REM The INF comes from the device's own driver key, then the class key's
REM InfPath; the store folder is matched by that INF name, so no package hash
REM is needed.
set "INF="
set "INFDIR="
set "INFNAME="
set "DRVKEY="
set "INFPATH="
for /f "tokens=3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Enum\!DEV!" /v Driver 2^>nul ^| findstr /i "REG_SZ"') do set "DRVKEY=%%a"
if not defined DRVKEY exit /b 0
call :log "      driver key : !DRVKEY!"
for /f "tokens=3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Class\!DRVKEY!" /v InfPath 2^>nul ^| findstr /i "REG_SZ"') do set "INFPATH=%%a"
if not defined INFPATH exit /b 0
for %%i in ("!INFPATH!") do set "INFNAME=%%~ni"
for /d %%d in ("%SystemRoot%\System32\DriverStore\FileRepository\!INFNAME!.inf_*") do (
    if exist "%%~fd\!INFNAME!.inf" set "INFDIR=%%~fd"
)
exit /b 0

:missing_companion
REM MISSING is set to the first declared companion with no SCM key. An empty
REM value means the device's companions are all registered.
set "MISSING="
if not defined COMPANIONS exit /b 0
for %%c in (!COMPANIONS!) do (
    if not defined MISSING (
        reg query "HKLM\SYSTEM\CurrentControlSet\Services\%%c" >nul 2>&1
        if errorlevel 1 set "MISSING=%%c"
    )
)
exit /b 0

:report_devices
pnputil /enum-devices /class Camera 2>&1 | findstr /C:"Instance ID" /C:"Status" /C:"Driver Name" > "%TMP%"
for /f "usebackq delims=" %%L in ("%TMP%") do call :log "        %%L"
del "%TMP%" >nul 2>&1
exit /b 0

:report_companions
if not defined COMPANIONS (
    call :log "        no companion service declared by the device"
    exit /b 0
)
for %%c in (!COMPANIONS!) do call :one_companion %%c
exit /b 0

:one_companion
REM %1 = service name. A missing SCM key is reported, not treated as fatal.
sc.exe query %1 2>&1 | findstr /C:"SERVICE_NAME" /C:"STATE" /C:"FAILED" > "%TMP%"
if not errorlevel 1 goto :companion_lines
call :log "        %1: not installed"
exit /b 0

:companion_lines
for /f "usebackq delims=" %%L in ("%TMP%") do call :log "        %%L"
del "%TMP%" >nul 2>&1
exit /b 0

:show_interfaces
REM Interface lines only - the DEV=/COMPANION= header is dropped.
if not exist "%TBL%" exit /b 0
> "%TMP%" findstr /v /b /c:"DEV=" /c:"COMPANION=" "%TBL%" 2>nul
for /f "usebackq delims=" %%L in ("%TMP%") do call :log "        %%L"
del "%TMP%" >nul 2>&1
exit /b 0
