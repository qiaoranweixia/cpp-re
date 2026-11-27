# 验证被控端: (1) 按键注入照常; (2) 控制端半路断开时, 未抬起的键会被补抬起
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

$log = 'F:\cpp interview\1\_archive\logs\agent_release.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check7\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check7\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

# 注入一个"按下不抬"的键(模拟控制端中途断线前只发过按下)
Set-CtlText ([W]::GetDlgItem($main, 1022)) 'key 0x87 down'
Click ([W]::GetDlgItem($main, 1023))
Start-Sleep -Milliseconds 800

# 直接杀掉客户端 = 半路断开
$cli.Kill()
Start-Sleep -Milliseconds 1200

"---- 被控端日志(尾部) ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log -Tail 8) -join "`n" } else { '无日志' }
if (-not $agent.HasExited) { $agent.Kill() }
