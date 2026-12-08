# 截游戏窗口（PrintWindow，不激活窗口、不动焦点）。
# 用法: shot.ps1 -Out <png> [-Overlay <png>]   # -Overlay 同时把覆盖层窗口单独截一张（透明处是黑的）
param([string]$Out, [string]$Overlay = '')
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public class Shot {
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
'@
function Save-Window([IntPtr]$h, [string]$path) {
  $r = New-Object Shot+RECT
  [void][Shot]::GetClientRect($h, [ref]$r)
  $bmp = New-Object System.Drawing.Bitmap $r.R, $r.B
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $hdc = $g.GetHdc()
  $ok = [Shot]::PrintWindow($h, $hdc, 3)   # PW_CLIENTONLY | PW_RENDERFULLCONTENT
  $g.ReleaseHdc($hdc); $g.Dispose()
  $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
  "ok=$ok size=$($r.R)x$($r.B) -> $path"
}
$p = Get-Process tlou-ii -ErrorAction Stop | Select-Object -First 1
if ($Overlay) {
  $oh = [Shot]::FindWindowW('Tlou2EspOverlay', 'TLOU2 ESP Overlay')
  if ($oh -ne [IntPtr]::Zero) { Save-Window $oh $Overlay } else { 'overlay window not found' }
}
Save-Window $p.MainWindowHandle $Out
"foreground_is_game=$([Shot]::GetForegroundWindow() -eq $p.MainWindowHandle)"
