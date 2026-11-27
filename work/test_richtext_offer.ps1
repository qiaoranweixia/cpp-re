# 验证: 本机剪贴板含 HTML 时, 客户端 OFFER 的 fmt 应带 RC_CF_HTML(0x4)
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
Add-Type -AssemblyName System.Windows.Forms
function Click([IntPtr]$h) { [W]::SendMessageA($h, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }
function Get-CtlText([IntPtr]$h) {
  $len = [int][W]::SendMessageW($h, 0x000E, [IntPtr]::Zero, [IntPtr]::Zero)
  if ($len -le 0) { return '' }
  $b = New-Object System.Text.StringBuilder ($len + 2)
  [W]::SendMessageW($h, 0x000D, [IntPtr]($len + 1), $b) | Out-Null
  return $b.ToString()
}
function Set-CtlText([IntPtr]$h, [string]$t) { [W]::SendMessageW($h, 0x000C, [IntPtr]::Zero, $t) | Out-Null }

$log = 'F:\cpp interview\1\_archive\logs\agent_rich.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check12\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check12\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

# 剪贴板同时放 HTML Format + 纯文本
$html = "Version:0.9`r`n<html><body><!--StartFragment--><b>rich-test</b><!--EndFragment--></body></html>"
$d = New-Object System.Windows.Forms.DataObject
$d.SetData('HTML Format', $html)
$d.SetData('Rich Text Format', '{\rtf1\ansi rich-test}')
$d.SetText('rich-test')
$ok = $false
for ($try = 0; $try -lt 10 -and -not $ok; $try++) {
  try { [System.Windows.Forms.Clipboard]::SetDataObject($d, $true); $ok = $true }
  catch { Start-Sleep -Milliseconds 120 }
}
"clipboard-set=$ok"
Start-Sleep -Milliseconds 900

"---- 客户端日志里的剪贴板行 ----"
((Get-CtlText ([W]::GetDlgItem($main, 1015))) -split "`r?`n" | Select-String -Pattern 'clip:|剪贴板' | Select-Object -Last 8) -join "`n"
"---- 被控端日志里的剪贴板行 ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log | Select-String -Pattern 'clip:') | Select-Object -Last 8 }

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
