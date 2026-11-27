# 验证剪贴板事件通知: 本机复制后, 被控端日志应在 <150ms 内收到 client 的 OFFER(旧轮询要等最多 300ms)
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

$log = 'F:\cpp interview\1\_archive\logs\agent_cliplisten.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check10\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check10\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))
$before = (Get-Content -LiteralPath $log -ErrorAction SilentlyContinue | Measure-Object).Count

$t0 = [DateTime]::Now
Set-Clipboard -Value ('clip-event-test-' + (Get-Random))
$hit = $null
for ($i = 0; $i -lt 100; $i++) {
  Start-Sleep -Milliseconds 10
  $lines = Get-Content -LiteralPath $log -ErrorAction SilentlyContinue
  if ($lines.Count -gt $before) {
    $new = $lines[$before..($lines.Count - 1)] | Select-String -Pattern 'clip: peer offer'
    if ($new) { $hit = $new[0].Line; break }
  }
}
$ms = [int]([DateTime]::Now - $t0).TotalMilliseconds
if ($hit) { "OFFER 到达耗时: ${ms} ms"; "日志: $hit" } else { "1000ms 内没看到 peer offer" }

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
