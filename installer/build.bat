@echo off
REM GTX Broadcast - Windows installer build (GTX + RTX, no Tensor cores required)
REM Run on Windows 10/11 with Python 3.10+ installed via python.org (py launcher).
setlocal
py -V:3.15 -m venv .venv-build
call .venv-build\Scripts\activate.bat
python -m pip install --upgrade pip
pip install -r ..\requirements.txt
pip install pyinstaller
pyinstaller --noconfirm --clean --windowed --name GTXBroadcast ^
  --collect-submodules gtx_broadcast ^
  --add-data "..\docs;docs" ^
  ..\GTXBroadcast.py
echo.
echo EXE in dist\GTXBroadcast\GTXBroadcast.exe
echo Next: compile installer\GTXBroadcast.iss with Inno Setup 6 to get Setup-GTXBroadcast.exe
endlocal
