# 录制键盘的最小验证: 不连接被控端, 只验证"画面按键 -> 录制文本"
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern IntPtr FindWindowA(string cls, string title);
  [DllImport("user32.dll")] public static extern IntPtr FindWindowExA(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageA(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, StringBuilder lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
}
"@
Add-Type -TypeDefinition $src

$exe = 'F:\cpp interview\1\x64\check3\client.exe'
$p = Start-Process -FilePath $exe -PassThru
Start-Sleep -Milliseconds 1200

$main = $p.MainWindowHandle
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)
"main=$main view=$view"

$btnStart = [W]::GetDlgItem($main, 1032)   # IDC_BTN_RECSTART
$btnStop  = [W]::GetDlgItem($main, 1033)   # IDC_BTN_RECSTOP
$edOut    = [W]::GetDlgItem($main, 1034)   # IDC_EDIT_RECOUT
$edCon    = [W]::GetDlgItem($main, 1021)   # IDC_CMD_OUT
"start=$btnStart stop=$btnStop out=$edOut"

[W]::SendMessageA($btnStart, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # BM_CLICK
Start-Sleep -Milliseconds 300

foreach ($k in 0x41, 0x42, 0x43) {          # A B C
  [W]::SendMessageA($view, 0x0100, [IntPtr]$k, [IntPtr](1 -shl 16)) | Out-Null  # WM_KEYDOWN
  Start-Sleep -Milliseconds 60
  [W]::SendMessageA($view, 0x0101, [IntPtr]$k, [IntPtr]((1 -shl 16) -bor (1 -shl 30))) | Out-Null  # WM_KEYUP
}
Start-Sleep -Milliseconds 200
[W]::SendMessageA($btnStop, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
Start-Sleep -Milliseconds 300

function Get-CtlText([IntPtr]$h) {
  $len = [int][W]::SendMessageW($h, 0x000E, [IntPtr]::Zero, [IntPtr]::Zero)   # WM_GETTEXTLENGTH
  if ($len -le 0) { return '' }
  $b = New-Object System.Text.StringBuilder ($len + 2)
  [W]::SendMessageW($h, 0x000D, [IntPtr]($len + 1), $b) | Out-Null           # WM_GETTEXT
  return $b.ToString()
}

"---- 录制框内容 ----"
Get-CtlText $edOut
"---- 结束 ----"

"---- 控制台输出 ----"
((Get-CtlText $edCon) -split "`r?`n" | Select-Object -Last 14) -join "`n"
"---- 结束 ----"

if (-not $p.HasExited) { $p.Kill() }
