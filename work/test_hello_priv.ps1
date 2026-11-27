# 验证: 被控端 HELLO 里带权限标记, 客户端会显示普通权限警告
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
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

$log = 'F:\cpp interview\1\_archive\logs\agent_priv.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check14\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check14\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"---- 客户端控制台: 版本/权限 ----"
((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-String -Pattern '版本|权限' | Select-Object -First 4) -join "`n"
if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
