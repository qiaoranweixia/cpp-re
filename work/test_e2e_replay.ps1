# 端到端: 本地被控端(9998) + 客户端连接 -> 录制按键(F24) -> 回放到被控端 -> 查两端日志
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

function Get-CtlText([IntPtr]$h) {
  $len = [int][W]::SendMessageW($h, 0x000E, [IntPtr]::Zero, [IntPtr]::Zero)
  if ($len -le 0) { return '' }
  $b = New-Object System.Text.StringBuilder ($len + 2)
  [W]::SendMessageW($h, 0x000D, [IntPtr]($len + 1), $b) | Out-Null
  return $b.ToString()
}
function Click([IntPtr]$h) { [W]::SendMessageA($h, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }

$log = 'F:\cpp interview\1\_archive\logs\agent_e2e.log'
if (Test-Path $log) { Remove-Item -LiteralPath $log -Force }

$agent = Start-Process -FilePath 'F:\cpp interview\1\x64\check4\RemoteControl.exe' `
  -ArgumentList '--port','9998','--root','"F:\cpp interview\1\samples"','--log',('"' + $log + '"') -PassThru
Start-Sleep -Seconds 1

$cli = Start-Process -FilePath 'F:\cpp interview\1\x64\check4\client.exe' -ArgumentList '127.0.0.1','9998' -PassThru
Start-Sleep -Milliseconds 1500
$main = $cli.MainWindowHandle
$view = [W]::FindWindowExA($main, [IntPtr]::Zero, 'RCViewClass', $null)

# 界面里的 IP/端口输入框才是真正用于连接的(命令行只填 g_ip/g_port), 直接写控件
function Set-CtlText([IntPtr]$h, [string]$t) {
  [W]::SendMessageW($h, 0x000C, [IntPtr]::Zero, $t) | Out-Null   # WM_SETTEXT
}
Set-CtlText ([W]::GetDlgItem($main, 1001)) '127.0.0.1'   # IDC_EDIT_IP
Set-CtlText ([W]::GetDlgItem($main, 1002)) '9998'        # IDC_EDIT_PORT
Click ([W]::GetDlgItem($main, 1003))            # 连接
Start-Sleep -Milliseconds 1800
"状态栏: " + (Get-CtlText ([W]::GetDlgItem($main, 1016)))

Click ([W]::GetDlgItem($main, 1032))            # 开始录制
Start-Sleep -Milliseconds 250
foreach ($i in 1..3) {
  [W]::SendMessageA($view, 0x0100, [IntPtr]0x87, [IntPtr](1 -shl 16)) | Out-Null   # F24 down
  Start-Sleep -Milliseconds 90
  [W]::SendMessageA($view, 0x0101, [IntPtr]0x87, [IntPtr]((1 -shl 16) -bor (1 -shl 30))) | Out-Null
  Start-Sleep -Milliseconds 60
}
Click ([W]::GetDlgItem($main, 1033))            # 停止录制
Start-Sleep -Milliseconds 300
"录制内容: " + (Get-CtlText ([W]::GetDlgItem($main, 1034))).Trim()

Click ([W]::GetDlgItem($main, 1036))            # 回放(IDC_BTN_RECPLAY)
Start-Sleep -Seconds 2

"---- 客户端控制台尾部 ----"
((Get-CtlText ([W]::GetDlgItem($main, 1021))) -split "`r?`n" | Select-Object -Last 6) -join "`n"
"---- 被控端日志 ----"
if (Test-Path $log) { (Get-Content -LiteralPath $log -Tail 20) -join "`n" } else { '无日志文件' }

if (-not $cli.HasExited) { $cli.Kill() }
if (-not $agent.HasExited) { $agent.Kill() }
