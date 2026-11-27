# 两段验证:
#  A) 不连接: 录 CapsLock 3按 -> 回放端=控制端(本机) -> 数 CapsLock 翻转次数(验证解析/down-up 映射)
#  B) 连接本地被控端(9998): 控制台执行 key 0x87(F24) -> 看被控端日志有没有 input key(验证发送/注入链)
$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern IntPtr FindWindowExA(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageA(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wp, StringBuilder lp);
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

$log = 'F:\cpp interview\1\_archive\logs\agent_paths.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }

$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check4\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)

# ---------- A) 本机回放: CapsLock ----------
Click ([W]::GetDlgItem($main, 1032))          # 开始录制
Start-Sleep -Milliseconds 200
foreach ($i in 1..3) {
  [W]::SendMessageA($view, 0x0100, [IntPtr]0x14, [IntPtr](1 -shl 16)) | Out-Null          # WM_KEYDOWN CapsLock
  Start-Sleep -Milliseconds 80
  [W]::SendMessageA($view, 0x0101, [IntPtr]0x14, [IntPtr]((1 -shl 16) -bor (1 -shl 30))) | Out-Null
  Start-Sleep -Milliseconds 60
}
Click ([W]::GetDlgItem($main, 1033))          # 停止录制
Start-Sleep -Milliseconds 250
"录制内容:`n" + (Get-CtlText ([W]::GetDlgItem($main, 1034))).Trim()

# 回放端下拉 -> 控制端(本机执行) = index 1
$cb = [W]::GetDlgItem($main, 1092)
[W]::SendMessageA($cb, 0x014E, [IntPtr]1, [IntPtr]::Zero) | Out-Null                  # CB_SETCURSEL
$wp = [IntPtr](1092 -bor (1 -shl 16))                                                  # CBN_SELCHANGE
[W]::SendMessageA($main, 0x0111, $wp, $cb) | Out-Null                                  # WM_COMMAND
Start-Sleep -Milliseconds 150

$initial = [Console]::CapsLock
$toggles = 0
$prev = $initial
Click ([W]::GetDlgItem($main, 1036))          # 回放
for ($t = 0; $t -lt 60; $t++) {
  Start-Sleep -Milliseconds 50
  $now = [Console]::CapsLock
  if ($now -ne $prev) { $toggles++; $prev = $now }
}
"CapsLock: 初始=$initial 翻转=$toggles 次, 结束=$prev"
"客户端控制台尾部:`n" + (((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-Object -Last 5) -join "`n")

[Console]::CapsLock = $initial   # 还原 CapsLock 状态

# ---------- B) 发到被控端: 控制台 key 命令 ----------
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check4\RemoteControl.exe' `
  -ArgumentList '--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1

Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1500
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

Set-CtlText ([W]::GetDlgItem($main, 1022)) 'key 0x87'   # IDC_CMD_IN
Click ([W]::GetDlgItem($main, 1023))                    # 执行
Start-Sleep -Milliseconds 1200

"---- 被控端日志(尾部) ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log -Tail 6) -join "`n" } else { '无日志' }

# ---------- C) 回放端=被控端: 同一段 CapsLock 录制, 应在本机翻转 3 次 ----------
$cb = [W]::GetDlgItem($main, 1092)
[W]::SendMessageA($cb, 0x014E, [IntPtr]0, [IntPtr]::Zero) | Out-Null     # CB_SETCURSEL -> index0 被控端
[W]::SendMessageA($main, 0x0111, [IntPtr](1092 -bor (1 -shl 16)), $cb) | Out-Null
Start-Sleep -Milliseconds 150

$base = [Console]::CapsLock
$tog2 = 0
$prev2 = $base
Click ([W]::GetDlgItem($main, 1036))            # 回放(被控端)
for ($t = 0; $t -lt 80; $t++) {
  Start-Sleep -Milliseconds 50
  $now = [Console]::CapsLock
  if ($now -ne $prev2) { $tog2++; $prev2 = $now }
}
"被控端回放 CapsLock: 初始=$base 翻转=$tog2 次, 结束=$prev2"
"客户端控制台尾部:`n" + (((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-Object -Last 4) -join "`n")

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
