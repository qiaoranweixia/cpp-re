@echo off
set LOG=F:\cpp interview\1\_archive\logs\schtasks_test.log
schtasks /Create /TN "RC_Quote_Test" /TR "\"F:\cpp interview\1\x64\check13\RemoteControl.exe\" --port 9999" /SC ONLOGON /F > "%LOG%" 2>&1
schtasks /Query /TN "RC_Quote_Test" /XML >> "%LOG%" 2>&1
schtasks /Delete /TN "RC_Quote_Test" /F >> "%LOG%" 2>&1
