@echo off
REM Temporary A/B helper: deploy the built DLL, restart Frame Server so nothing
REM keeps the previous build's class factory, publish under a new name and
REM rebuild the virtual camera.
set APP=C:\Program Files (x86)\GTXBroadcast
copy /Y "C:\Users\Bored\Desktop\Projects\NVIDIA Broadcast\build-cpp\ZanpharVcamMF.dll" "%APP%\ZanpharVcamMF.dll"
net stop FrameServer /y > nul 2>&1
net start FrameServer > nul 2>&1
cd /d "%APP%"
set ZANPHAR_VCAM_REFRESH=1
mf_register.exe
echo registered: & reg query "HKLM\Software\Classes\CLSID\{B84D2F1A-3E5C-4A7B-9D2E-6F8A0B4C7D21}\InprocServer32" /ve
