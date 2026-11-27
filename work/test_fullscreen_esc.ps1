# 验证: 全屏后按 Esc 能退出全屏(无需连接)
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern IntPtr FindWindowExA(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageA(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, StringBuilder lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
}
"@
Add-Type -TypeDefinition $src
function Click([IntPtr]$h) { [W]::SendMessageA($h, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }
function Get-CtlText([IntPtr]$h) {
  $len = [int][W]::SendMessageW($h, 0x000E, [IntPtr]::Zero, [IntPtr]::Zero)
  if ($len -le 0) { return '' }
  $b = New-Object System.Text.StringBuilder ($len + 2)
  [W]::SendMessageW($h, 0x000D, [IntPtr]($len + 1), $b) | Out-Null
  return $b.ToString()
}

$p = Start-Process -FilePath 'F:\cpp interview\1\x64\check13\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $p.MainWindowHandle

Click ([W]::GetDlgItem($main, 1084))   # IDC_BTN_FULLSCREEN
Start-Sleep -Milliseconds 400
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)
[W]::SetForegroundWindow($main) | Out-Null
[W]::SendMessageA($view, 0x0201, [IntPtr]1, [IntPtr]0x000A000A) | Out-Null   # 点画面拿焦点
[W]::SendMessageA($view, 0x0202, [IntPtr]0, [IntPtr]0x000A000A) | Out-Null
Start-Sleep -Milliseconds 200

"进入后日志: " + (((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-String -Pattern '全屏' | Select-Object -Last 1) -join '')

[W]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero)     # Esc down
Start-Sleep -Milliseconds 80
[W]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)     # Esc up
Start-Sleep -Milliseconds 500

"退出后日志: " + (((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-String -Pattern '全屏' | Select-Object -Last 2) -join ' | ')

if (-not $p.HasExited) { $p.Kill() }
