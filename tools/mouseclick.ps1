# Real mouse input at screen coordinates (reproduces physical clicks).
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools/mouseclick.ps1 1530 1056 right
param([int]$x, [int]$y, [string]$btn)
Add-Type -Namespace GtxMouse -Name Win -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
'@
[GtxMouse.Win]::SetCursorPos($x, $y) | Out-Null
Start-Sleep -Milliseconds 150
if ($btn -eq 'right') {
  [GtxMouse.Win]::mouse_event(0x0008, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [GtxMouse.Win]::mouse_event(0x0010, 0, 0, 0, [UIntPtr]::Zero)
} elseif ($btn -eq 'double') {
  for ($i = 0; $i -lt 2; $i++) {
    [GtxMouse.Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 60
    [GtxMouse.Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 80
  }
} else {
  [GtxMouse.Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [GtxMouse.Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
}
Write-Host "real $btn click at $x,$y"
