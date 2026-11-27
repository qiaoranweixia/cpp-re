# 实测: 任务管理器在前台时, 管理员/普通权限被控端的鼠标注入是否有效
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageA(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, StringBuilder lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  public struct POINT { public int X; public int Y; }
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
function Set-CtlText([IntPtr]$h, [string]$t) { [W]::SendMessageW($h, 0x000C, [IntPtr]::Zero, $t) | Out-Null }
function Run-Cmd([IntPtr]$main, [string]$cmd) {
  Set-CtlText ([W]::GetDlgItem($main, 1022)) $cmd
  Click ([W]::GetDlgItem($main, 1023))
}
function CursorPos() { $p = New-Object W+POINT; [W]::GetCursorPos([ref]$p) | Out-Null; return "$($p.X),$($p.Y)" }
function ForegroundTitle() { $sb = New-Object System.Text.StringBuilder 256; [W]::GetWindowTextW([W]::GetForegroundWindow(), $sb, 256) | Out-Null; return $sb.ToString() }

$log = 'F:\cpp interview\1\_archive\logs\agent_tm_mouse.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }

# 管理员被控端(提权启动)
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check14\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -Verb RunAs -PassThru
Start-Sleep -Seconds 2
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check14\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 2000
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))
"被控端权限: " + (((Get-Content -LiteralPath $log -ErrorAction SilentlyContinue) | Select-String 'privilege' | Select-Object -First 1) -join '')

# 打开任务管理器(本机), 等它到前台
Start-Process taskmgr.exe | Out-Null
Start-Sleep -Seconds 2
"前台窗口: " + (ForegroundTitle)
"任务管理器进程: " + ((Get-Process Taskmgr -ErrorAction SilentlyContinue | Measure-Object).Count)

$p0 = CursorPos
Run-Cmd $main 'mouse 300 300'
Start-Sleep -Milliseconds 700
$p1 = CursorPos
Run-Cmd $main 'mouse 800 400'
Start-Sleep -Milliseconds 700
$p2 = CursorPos
"光标: 初始=$p0 -> (300,300)后=$p1 -> (800,400)后=$p2"
"客户端控制台尾部:"
((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-Object -Last 4) -join "`n"

Start-Process -FilePath 'taskkill.exe' -ArgumentList '/f','/im','taskmgr.exe' -Verb RunAs -Wait -ErrorAction SilentlyContinue
if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
