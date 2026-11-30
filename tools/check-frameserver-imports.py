import os
import re
import subprocess

DLL = r"C:/Windows/System32/FrameServer.dll"
out = subprocess.run(["objdump", "-p", DLL], capture_output=True, text=True, errors="ignore").stdout

names = [m.group(1) for m in re.finditer(r"DLL Name: (\S+)", out)]
print("imported DLLs:", len(names))

sysdirs = [r"C:\Windows\System32", r"C:\Windows\SysWOW64", r"C:\Windows\System32\downlevel"]
for n in names:
    found = [d for d in sysdirs if os.path.exists(os.path.join(d, n))]
    print(("  OK   " if found else "  MISS ") + n)
