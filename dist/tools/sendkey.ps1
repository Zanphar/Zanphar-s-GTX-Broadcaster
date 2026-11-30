# Sends a WM_KEYDOWN+WM_KEYUP pair to the first visible child matching prefix
# (walks main window children, then owned popups like the specs dialog).
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools/sendkey.ps1 "Close" 27
param([string]$prefix, [int]$vk)
Add-Type -Namespace GtxKey -Name Win -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumWin cb, IntPtr l);
public delegate bool EnumWin(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumWin cb, IntPtr l);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder s, int n);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
[DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
'@
$script:main = [IntPtr]::Zero
$top = {
  param($h, $l)
  $c = New-Object Text.StringBuilder 128
  [GtxKey.Win]::GetClassName($h, $c, 128) | Out-Null
  if ($c.ToString() -eq 'GTXBroadcast') { $script:main = $h }
  return $true
}
[GtxKey.Win]::EnumWindows($top, [IntPtr]::Zero) | Out-Null
if ($script:main -eq [IntPtr]::Zero) { Write-Host 'main window not found'; exit 1 }
$script:found = [IntPtr]::Zero
$script:want = $prefix
$cb = {
  param($h, $l)
  if ([GtxKey.Win]::IsWindowVisible($h)) {
    $sb = New-Object Text.StringBuilder 128
    [GtxKey.Win]::GetWindowText($h, $sb, 128) | Out-Null
    if ($sb.ToString() -like ($script:want + '*')) { $script:found = $h }
  }
  return $true
}
[GtxKey.Win]::EnumChildWindows($script:main, $cb, [IntPtr]::Zero) | Out-Null
if ($script:found -eq [IntPtr]::Zero) {
  $tops = {
    param($h, $l)
    if ([GtxKey.Win]::IsWindowVisible($h)) {
      [GtxKey.Win]::EnumChildWindows($h, $cb, [IntPtr]::Zero) | Out-Null
    }
    return $true
  }
  [GtxKey.Win]::EnumWindows($tops, [IntPtr]::Zero) | Out-Null
}
if ($script:found -eq [IntPtr]::Zero) { Write-Host "target '$prefix' not found"; exit 1 }
# WM_KEYDOWN = 0x100, WM_KEYUP = 0x101
[GtxKey.Win]::SendMessage($script:found, 0x100, [IntPtr]$vk, [IntPtr]::Zero) | Out-Null
[GtxKey.Win]::SendMessage($script:found, 0x101, [IntPtr]$vk, [IntPtr]::Zero) | Out-Null
Write-Host "sent key $vk to '$prefix'"
