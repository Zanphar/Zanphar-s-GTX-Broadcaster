@echo off
rem ===========================================================================
rem  cam_diag.bat - camera diagnostics and in-place repairs, one entry point
rem ===========================================================================
rem  Everything here came out of tracking down "the webcam enumerates but no
rem  app can capture". Each step is independent and logs its own result to
rem  tools\cam_diag.log, so a run can be attributed instead of guessed at.
rem
rem  Usage:  cam_diag.bat list          show the steps
rem          cam_diag.bat 1             run one step
rem
rem    1  status      read-only snapshot + watchable probes           no admin
rem    2  interfaces  open each KS interface path directly            no admin
rem    3  devnode     restart the camera devnode chain                admin
rem    4  replug      disable/enable the composite parent (soft swap) admin
rem    5  reenum      remove the devnode subtree and rescan USB       admin
rem    6  services    bounce camsvc, then FrameServerMonitor+Server   admin
rem    7  filters     drop a companion filter that cannot attach      admin
rem       restore     put that filter declaration back                 admin
rem    8  vcam on|off switch our own virtual camera out of the way    admin
rem    9  trace       ETW file/registry trace across a server start   admin
rem   10  port        power-cycle the root hub the camera hangs off  admin
rem
rem  Steps 3-9 need an elevated prompt. All of them are reversible: the only
rem  persistent change is step 7, whose original key is exported to
rem  tools\cam_diag_filters_backup.reg before it touches anything.
rem
rem  The instance ids below are this machine's webcam. If the camera is moved
rem  to another port, refresh them with:
rem      pnputil /enum-devices /class Camera
rem ===========================================================================
setlocal
set "BASE=%~dp0"
set "LOG=%BASE%cam_diag.log"
set "DEV=USB\VID_048E&PID_0880"
set "CAM=%DEV%&MI_00\6&23884205&0&0000"
set "AUD=%DEV%&MI_02\6&23884205&0&0002"
set "PARENT=%DEV%\SN0001"
set "VCAM=SWD\VCAMDEVAPI\DE8055F978B4F0C11ADD0FD1267B980DFE859723246F1458097AF6E7B4403500"
set "DEVKEY=HKLM\SYSTEM\CurrentControlSet\Enum\%CAM%"
set "BIN=%BASE%..\build-cpp"
set "CH=Microsoft-Windows-MF-FrameServer/Camera_FrameServer"

if "%~1"=="" goto usage
if /i "%~1"=="list" goto usage
if "%~1"=="1" goto s1
if "%~1"=="2" goto s2
if "%~1"=="3" goto s3
if "%~1"=="4" goto s4
if "%~1"=="5" goto s5
if "%~1"=="6" goto s6
if "%~1"=="7" goto s7
if /i "%~1"=="restore" goto s7restore
if "%~1"=="8" goto s8
if "%~1"=="9" goto s9
if "%~1"=="10" goto s10
echo Unknown step "%~1".
goto usage

:usage
echo cam_diag.bat - webcam diagnostics and repairs
echo.
echo   1  status      read-only snapshot + watchable probes           no admin
echo   2  interfaces  open each KS interface path directly            no admin
echo   3  devnode     restart the camera devnode chain                admin
echo   4  replug      disable/enable the composite parent (soft swap) admin
echo   5  reenum      remove the devnode subtree and rescan USB       admin
echo   6  services    bounce camsvc, then FrameServerMonitor+Server   admin
echo   7  filters     drop a companion filter that cannot attach      admin
echo      restore     put that filter declaration back                admin
echo   8  vcam on     disable our virtual camera (vcam off to restore) admin
echo   9  trace       ETW file/registry trace across a server start   admin
echo  10  port        power-cycle the root hub the camera hangs off  admin
echo.
echo Log: %LOG%
exit /b 0

rem ---------------------------------------------------------------------------
rem 1 - status: nothing is changed here. The probes answer "which layer breaks":
rem ks_probe opens the driver's interfaces, mf_capture_probe activates a device
rem source, ds_capture_probe binds a DirectShow filter and counts frames,
rem of returning is named by its own watchdog.
rem ---------------------------------------------------------------------------
:s1
echo [%DATE% %TIME%] step 1 status>> "%LOG%"
echo.>> "%LOG%"
echo === device>> "%LOG%"
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
powershell -NoProfile -Command "Get-PnpDeviceProperty -InstanceId '%CAM%' -KeyName 'DEVPKEY_Device_DriverVersion','DEVPKEY_Device_ProblemCode' -EA 0 | ForEach-Object { $_.KeyName + ' = ' + $_.Data }">> "%LOG%" 2>&1
echo === services>> "%LOG%"
powershell -NoProfile -Command "Get-Service camsvc,FrameServer,FrameServerMonitor -EA 0 | ForEach-Object { $_.Name + ' = ' + $_.Status }">> "%LOG%" 2>&1
echo === devnode key>> "%LOG%"
powershell -NoProfile -Command "$k='%DEVKEY%'; foreach ($n in @('LowerFilters','UpperFilters')) { $v=(Get-ItemProperty -Path $k -Name $n -EA 0).$n; if ($v) { $n + ' = ' + ($v -join ',') } else { $n + ' = (none)' } }">> "%LOG%" 2>&1
echo === virtual camera>> "%LOG%"
pnputil /enum-devices /instanceid "%VCAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo === ks_probe>> "%LOG%"
if exist "%BIN%\ks_probe.exe" "%BIN%\ks_probe.exe">> "%LOG%" 2>&1
echo === mf_capture_probe>> "%LOG%"
if exist "%BIN%\mf_capture_probe.exe" "%BIN%\mf_capture_probe.exe" "USB Webcam">> "%LOG%" 2>&1
echo === ds_capture_probe>> "%LOG%"
if exist "%BIN%\ds_capture_probe.exe" "%BIN%\ds_capture_probe.exe" "USB Webcam">> "%LOG%" 2>&1
echo done - see "%LOG%"> "%LOG%._"
type "%LOG%._" >> "%LOG%"
del /q "%LOG%._"
echo Step 1 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 2 - interfaces: CreateFile on each category's interface path. "open ok"
rem means the driver accepts the device; a failure here is a registration or
rem power problem, not a capture problem.
rem ---------------------------------------------------------------------------
:s2
echo [%DATE% %TIME%] step 2 interfaces>> "%LOG%"
if not exist "%BIN%\ks_probe.exe" (
    echo ks_probe.exe not found - build it with build.bat>> "%LOG%"
    echo ks_probe.exe not found in %BIN%
    exit /b 1
)
"%BIN%\ks_probe.exe" "\\?\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\GLOBAL">> "%LOG%" 2>&1
"%BIN%\ks_probe.exe" "\\?\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\GLOBAL">> "%LOG%" 2>&1
"%BIN%\ks_probe.exe" "\\?\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{cc7bfb41-f175-11d1-a392-00e0291f3959}\GLOBAL">> "%LOG%" 2>&1
"%BIN%\ks_probe.exe" "\\?\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{65e8773e-8f56-11d0-a3b9-00a0c9223196}\GLOBAL">> "%LOG%" 2>&1
echo done>> "%LOG%"
echo Step 2 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 3 - devnode: PnP stop/start of the video and audio function nodes.
rem ---------------------------------------------------------------------------
:s3
echo [%DATE% %TIME%] step 3 devnode restart>> "%LOG%"
pnputil /restart-device "%CAM%">> "%LOG%" 2>&1
pnputil /restart-device "%AUD%">> "%LOG%" 2>&1
timeout /t 4 /nobreak >nul
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Step 3 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 4 - replug: disable then enable the composite parent, which removes and
rem re-adds every function. Software equivalent of pulling the cable, but it
rem does not power-cycle the port.
rem ---------------------------------------------------------------------------
:s4
echo [%DATE% %TIME%] step 4 replug>> "%LOG%"
pnputil /disable-device "%PARENT%">> "%LOG%" 2>&1
timeout /t 3 /nobreak >nul
pnputil /enable-device "%PARENT%">> "%LOG%" 2>&1
timeout /t 5 /nobreak >nul
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Step 4 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 5 - reenum: the deepest software reset. The subtree is removed and PnP
rem rebuilds the device, driver instance and KS filter from scratch.
rem ---------------------------------------------------------------------------
:s5
echo [%DATE% %TIME%] step 5 reenumerate>> "%LOG%"
pnputil /remove-device "%PARENT%" /subtree>> "%LOG%" 2>&1
timeout /t 3 /nobreak >nul
pnputil /scan-devices>> "%LOG%" 2>&1
timeout /t 8 /nobreak >nul
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Step 5 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 6 - services: camsvc is the capability access manager that camera access
rem goes through; FrameServerMonitor drives the frame server, so it is started
rem first. FrameServer exiting with 0x80070002 on idle is normal here and was
rem present while the camera still streamed - do not read it as the fault.
rem ---------------------------------------------------------------------------
:s6
echo [%DATE% %TIME%] step 6 services>> "%LOG%"
sc stop camsvc>> "%LOG%" 2>&1
timeout /t 3 /nobreak >nul
sc start camsvc>> "%LOG%" 2>&1
sc start FrameServerMonitor>> "%LOG%" 2>&1
timeout /t 3 /nobreak >nul
sc start FrameServer>> "%LOG%" 2>&1
timeout /t 5 /nobreak >nul
sc query camsvc | findstr /i "STATE">> "%LOG%" 2>&1
sc query FrameServer | findstr /i "STATE WIN32_EXIT_CODE">> "%LOG%" 2>&1
sc query FrameServerMonitor | findstr /i "STATE WIN32_EXIT_CODE">> "%LOG%" 2>&1
echo Step 6 finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 7 - filters: the camera devnode carries LowerFilters=WdmCompanionFilter
rem while that driver is stopped and no CompanionServiceList is present, so it
rem can never attach. Back the key up, then drop the declaration and restart
rem the node. "cam_diag.bat restore" puts it back.
rem ---------------------------------------------------------------------------
:s7
echo [%DATE% %TIME%] step 7 filters>> "%LOG%"
reg export "%DEVKEY%" "%BASE%cam_diag_filters_backup.reg" /y>> "%LOG%" 2>&1
reg query "%DEVKEY%" /v LowerFilters>> "%LOG%" 2>&1
reg delete "%DEVKEY%" /v LowerFilters /f>> "%LOG%" 2>&1
pnputil /restart-device "%CAM%">> "%LOG%" 2>&1
timeout /t 4 /nobreak >nul
reg query "%DEVKEY%" /v LowerFilters>> "%LOG%" 2>&1
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Step 7 finished. Restore with: cam_diag.bat restore
exit /b 0

:s7restore
echo [%DATE% %TIME%] step 7 restore>> "%LOG%"
reg add "%DEVKEY%" /v LowerFilters /t REG_MULTI_SZ /d WdmCompanionFilter /f>> "%LOG%" 2>&1
pnputil /restart-device "%CAM%">> "%LOG%" 2>&1
timeout /t 4 /nobreak >nul
reg query "%DEVKEY%" /v LowerFilters>> "%LOG%" 2>&1
echo Restore finished. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 8 - vcam: our own virtual camera is a device the frame server loads, so it
rem has to be removable from the picture when testing the physical camera.
rem "cam_diag.bat 8 on" enables it, "cam_diag.bat 8 off" disables it.
rem ---------------------------------------------------------------------------
:s8
if /i "%~2"=="off" goto s8off
if /i "%~2"=="on" goto s8on
echo Usage: cam_diag.bat 8 on^|off
exit /b 1
:s8off
echo [%DATE% %TIME%] step 8 virtual camera off>> "%LOG%"
pnputil /disable-device "%VCAM%">> "%LOG%" 2>&1
echo Virtual camera disabled. Re-enable with: cam_diag.bat 8 on
exit /b 0
:s8on
echo [%DATE% %TIME%] step 8 virtual camera on>> "%LOG%"
pnputil /enable-device "%VCAM%">> "%LOG%" 2>&1
pnputil /enum-devices /instanceid "%VCAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Virtual camera enabled. Results appended to "%LOG%".
exit /b 0

rem ---------------------------------------------------------------------------
rem 9 - trace: one short ETW window (file + registry) across a frame server
rem start, converted to CSV, so a missing file or value can be named. The CSV
rem is large; it is written to tools\cam_diag_trace.csv and worth deleting
rem afterwards.
rem ---------------------------------------------------------------------------
:s9
echo [%DATE% %TIME%] step 9 trace>> "%LOG%"
del /q "%BASE%cam_diag_trace.etl" 2>nul
wpr -start FileIO -filemode>> "%LOG%" 2>&1
wpr -start Registry -filemode>> "%LOG%" 2>&1
sc start FrameServer>> "%LOG%" 2>&1
timeout /t 5 /nobreak >nul
sc query FrameServer | findstr /i "STATE WIN32_EXIT_CODE">> "%LOG%" 2>&1
wpr -stop "%BASE%cam_diag_trace.etl">> "%LOG%" 2>&1
tracerpt "%BASE%cam_diag_trace.etl" -o "%BASE%cam_diag_trace.csv" -of CSV -y>> "%LOG%" 2>&1
echo Step 9 finished: "%BASE%cam_diag_trace.csv"
exit /b 0

rem ---------------------------------------------------------------------------
rem 10 - port: the camera hangs directly off the Intel xHCI root hub, so the
rem only reset left below a controller reset is to disable and re-enable that
rem root hub: every child is removed and re-added, which power-cycles the port
rem the way unplugging does. This blips EVERY device on that controller for a
rem few seconds. The children are logged first so the blast radius is on record.
rem ---------------------------------------------------------------------------
:s10
echo [%DATE% %TIME%] step 10 port power cycle>> "%LOG%"
echo === children of the root hub (these blip)>> "%LOG%"
powershell -NoProfile -Command "Get-PnpDevice -EA 0 | Where-Object { (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_Parent' -EA 0).Data -eq 'USB\ROOT_HUB30\4&1148bc98&0&0' } | ForEach-Object { $_.Status + ' ' + $_.Class + ' ' + $_.FriendlyName }">> "%LOG%" 2>&1
echo === restart root hub>> "%LOG%"
rem A disable/re-enable is refused: "Cannot disable critical system device".
rem This re-enumerates the hub and its ports instead, which is the strongest
rem reset Windows allows here. It does NOT drop VBUS, so a device whose UVC
rem streaming endpoint is wedged will still hang afterwards - that one needs
rem the cable pulled (or a port with a power switch).
pnputil /restart-device "USB\ROOT_HUB30\4&1148bc98&0&0">> "%LOG%" 2>&1
echo   exit=%ERRORLEVEL%>> "%LOG%"
timeout /t 6 /nobreak >nul
echo === rescan and state>> "%LOG%"
pnputil /scan-devices>> "%LOG%" 2>&1
timeout /t 4 /nobreak >nul
pnputil /enum-devices /instanceid "%CAM%" | findstr /i "Status Instance">> "%LOG%" 2>&1
pnputil /enum-devices /instanceid "USB\ROOT_HUB30\4&1148bc98&0&0" | findstr /i "Status Instance">> "%LOG%" 2>&1
echo Step 10 finished. Results appended to "%LOG%".
exit /b 0
