param([string]$key = "Esc")
$c = @'
[DllImport("user32.dll")] public static extern void keybd_event(byte bVk, byte bScan, int dwFlags, int dwExtra);
'@
Add-Type -MemberDefinition $c -Name GtxKey2 -Namespace TmpK
$codes = @{ Esc = 0x1B; Enter = 0x0D; Down = 0x28; Up = 0x26; F2 = 0x71; F3 = 0x72; F5 = 0x74; F6 = 0x75 }
$vk = $codes[$key]
if (-not $vk) { Write-Output "unknown key $key"; exit 1 }
if ($key -like "F*") {
  [TmpK.GtxKey2]::keybd_event(0x11, 0, 0, 0)
  [TmpK.GtxKey2]::keybd_event(0x12, 0, 0, 0)
  Start-Sleep -Milliseconds 60
}
[TmpK.GtxKey2]::keybd_event($vk, 0, 0, 0)
Start-Sleep -Milliseconds 80
[TmpK.GtxKey2]::keybd_event($vk, 0, 2, 0)
if ($key -like "F*") {
  [TmpK.GtxKey2]::keybd_event(0x12, 0, 2, 0)
  [TmpK.GtxKey2]::keybd_event(0x11, 0, 2, 0)
}
Write-Output "pressed $key"
