@echo off
rem restore autostart config to x64\Release_new\RemoteControl.exe --port 9999
rem 1) kill leftover elevated test agents on 9998 (my test instances)
taskkill /f /pid 36856 >nul 2>&1
taskkill /f /pid 12984 >nul 2>&1
rem 2) service binPath back
sc stop RemoteControlService >nul 2>&1
sc config RemoteControlService binPath= "\"F:\cpp interview\1\x64\Release_new\RemoteControl.exe\" --svc --port 9999"
rem 3) firewall inbound rule back
netsh advfirewall firewall delete rule name="RemoteControlAgent" >nul 2>&1
netsh advfirewall firewall add rule name="RemoteControlAgent" dir=in action=allow program="F:\cpp interview\1\x64\Release_new\RemoteControl.exe" enable=yes profile=any
rem 4) restart service with the restored path
timeout /t 2 /nobreak >nul
sc start RemoteControlService
