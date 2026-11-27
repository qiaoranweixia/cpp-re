# 验证系统快捷键接管: 连接本地被控端后, 用"真实输入"(keybd_event)按 Win 键,
# 期待: 客户端日志出现"本机系统快捷键已接管并转发到被控端"; 被控端日志出现注入记录。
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

$log = 'F:\cpp interview\1\_archive\logs\agent_kbhook.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }

$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check6\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check6\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

# 点一下画面 -> 画面窗口拿到键盘焦点(钩子只在画面有焦点时接管)
[W]::SendMessageA($view, 0x0201, [IntPtr]1, [IntPtr]0x000A000A) | Out-Null   # WM_LBUTTONDOWN
[W]::SendMessageA($view, 0x0202, [IntPtr]0, [IntPtr]0x000A000A) | Out-Null   # WM_LBUTTONUP
Start-Sleep -Milliseconds 200

# 真实输入按 Win 键(会触发低级键盘钩子)
[W]::keybd_event(0x5B, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 120
[W]::keybd_event(0x5B, 0, 2, [IntPtr]::Zero)   # KEYEVENTF_KEYUP
Start-Sleep -Milliseconds 500

"---- 客户端日志(找'系统快捷键'): ----"
((Get-CtlText ([W]::GetDlgItem($main, 1015))) -split "`r?`n" | Select-String -Pattern "快捷键" | Select-Object -First 5) -join "`n"

"---- 被控端日志(尾部): ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log -Tail 5) -join "`n" } else { '无日志' }

# 收尾: 用真实输入按一下 Esc(经过钩子->转发->被控端注入), 关掉可能被打开的本地开始菜单
[W]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero)
Start-Sleep -Milliseconds 60
[W]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero)
Start-Sleep -Milliseconds 300

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
