# 验证: (1) Ctrl+C/Ctrl+V 是否转发到被控端; (2) 本地剪贴板变化后同步通道是否上报到被控端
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
function Key([IntPtr]$h, [int]$vk, [bool]$down) {
  $lp = if ($down) { 1 -shl 16 } else { (1 -shl 16) -bor (1 -shl 30) }
  [W]::SendMessageA($h, $(if ($down) { 0x0100 } else { 0x0101 }), [IntPtr]$vk, [IntPtr]$lp) | Out-Null
}

$log = 'F:\cpp interview\1\_archive\logs\agent_clipkeys.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }

# --backup: 跳过"首次运行自我部署"(不会提权/改服务), 只作为普通测试被控端
$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check5\RemoteControl.exe' `
  -ArgumentList '--backup','--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1
$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check5\client.exe' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'
Click ([W]::GetDlgItem($main, 1003))
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

# 1) 关键场景: 本地剪贴板里放一个"文件"(CF_HDROP), 再按 Ctrl+V —— 必须转发给被控端而不是本地吞掉上传
Set-Clipboard -Path 'F:\cpp interview\1\README.md'
Start-Sleep -Milliseconds 200
foreach ($vk in 0x11, 0x43) { Key $view $vk $true; Start-Sleep -Milliseconds 40 }
foreach ($vk in 0x43, 0x11) { Key $view $vk $false; Start-Sleep -Milliseconds 40 }
Start-Sleep -Milliseconds 120
foreach ($vk in 0x11, 0x56) { Key $view $vk $true; Start-Sleep -Milliseconds 40 }
foreach ($vk in 0x56, 0x11) { Key $view $vk $false; Start-Sleep -Milliseconds 40 }
Start-Sleep -Milliseconds 400

# 2) 本地剪贴板(文本)变化 -> 应该上报给被控端
Set-Clipboard -Value ('rc-clip-test-' + (Get-Random))
Start-Sleep -Milliseconds 1500

"---- 被控端日志(全部) ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log) -join "`n" } else { '无日志' }

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
