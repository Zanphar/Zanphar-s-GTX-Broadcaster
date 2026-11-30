param([int]$x, [int]$y, [string]$button = "right")
$c = @'
[DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
[DllImport("user32.dll")] public static extern void mouse_event(int f, int dx, int dy, int d, int e);
'@
Add-Type -MemberDefinition $c -Name RClk2 -Namespace Tmp2
[Tmp2.RClk2]::SetCursorPos($x, $y)
Start-Sleep -Milliseconds 200
if ($button -eq "right") { $dn = 0x08; $up = 0x10 } else { $dn = 0x02; $up = 0x04 }
[Tmp2.RClk2]::mouse_event($dn, 0, 0, 0, 0)
Start-Sleep -Milliseconds 80
[Tmp2.RClk2]::mouse_event($up, 0, 0, 0, 0)
if ($button -eq "double") {
  Start-Sleep -Milliseconds 120
  [Tmp2.RClk2]::mouse_event(0x02, 0, 0, 0, 0)
  Start-Sleep -Milliseconds 80
  [Tmp2.RClk2]::mouse_event(0x04, 0, 0, 0, 0)
}
Write-Output "clicked $button $x,$y"
