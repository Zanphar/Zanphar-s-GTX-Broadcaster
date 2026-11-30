# Clicks a GTX Broadcast child button by text prefix (no coordinates needed).
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools/clickbtn.ps1 "Show system specs"
param([string]$prefix)
Add-Type -Namespace GtxBtn -Name Win -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumWin cb, IntPtr l);
public delegate bool EnumWin(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumWin cb, IntPtr l);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
[DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
public struct RECT { public int L, T, R, B; }
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
'@
$script:main = [IntPtr]::Zero
$top = {
  param($h, $l)
  $c = New-Object Text.StringBuilder 128
  [GtxBtn.Win]::GetClassName($h, $c, 128) | Out-Null
  if ($c.ToString() -eq 'GTXBroadcast') { $script:main = $h }
  return $true
}
[GtxBtn.Win]::EnumWindows($top, [IntPtr]::Zero) | Out-Null
if ($script:main -eq [IntPtr]::Zero) { Write-Host 'main window not found'; exit 1 }
$script:found = [IntPtr]::Zero
$script:want = $prefix
$cb = {
  param($h, $l)
  if ([GtxBtn.Win]::IsWindowVisible($h)) {
    $sb = New-Object Text.StringBuilder 128
    [GtxBtn.Win]::GetWindowText($h, $sb, 128) | Out-Null
    if ($sb.ToString() -like ($script:want + '*')) { $script:found = $h }
  }
  return $true
}
[GtxBtn.Win]::EnumChildWindows($script:main, $cb, [IntPtr]::Zero) | Out-Null
if ($script:found -eq [IntPtr]::Zero) {
  # Fall back to owned popups (e.g. the System Specifications dialog).
  $tops = {
    param($h, $l)
    if ([GtxBtn.Win]::IsWindowVisible($h)) {
      [GtxBtn.Win]::EnumChildWindows($h, $cb, [IntPtr]::Zero) | Out-Null
    }
    return $true
  }
  [GtxBtn.Win]::EnumWindows($tops, [IntPtr]::Zero) | Out-Null
}
if ($script:found -eq [IntPtr]::Zero) { Write-Host "button '$prefix' not found"; exit 1 }
if ($env:GTX_REALCLICK -eq '1') {
  $r = New-Object GtxBtn.Win+RECT
  [GtxBtn.Win]::GetWindowRect($script:found, [ref]$r) | Out-Null
  $x = ($r.L + $r.R) / 2; $y = ($r.T + $r.B) / 2
  [GtxBtn.Win]::SetCursorPos($x, $y) | Out-Null
  Start-Sleep -Milliseconds 120
  [GtxBtn.Win]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 60
  [GtxBtn.Win]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
  Write-Host "real-clicked '$prefix' at $x,$y"
} else {
  # BM_CLICK = 0x00F5
  [GtxBtn.Win]::SendMessage($script:found, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
  Write-Host "clicked '$prefix'"
}
