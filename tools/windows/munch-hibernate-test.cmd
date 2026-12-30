@echo off
rem Hibernation test for munch (POCO F4). See docs/hibernation-investigation.md.
rem
rem   munch-hibernate-test.cmd on      restart the phone after hibernating instead of turning it off
rem   munch-hibernate-test.cmd off     remove the setting again
rem   munch-hibernate-test.cmd result  show what the last starts looked like
rem   munch-hibernate-test.cmd codes   show the resume loader's error code on the screen when resuming fails
rem   munch-hibernate-test.cmd nocodes stop showing it
rem   munch-hibernate-test.cmd collect save the resume loader, boot settings and power settings in a zip file
rem
rem Windows reads the "on" setting only when it starts, so restart once after "on" and after "off".
rem "codes" needs no restart.
setlocal
set "KEY=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager"
set "NAME=PowerPolicySimulate"
rem Bit 12: once the hibernation image is written, restart instead of powering off.
set "RESET_AFTER_HIBERNATE=0x1000"
rem Log control option of the resume loader. Bits 4 and 5 print "Boot Diag Error. Code: ... Status: ...".
set "LOG_CONTROL=custom:15000081"
set "LOG_TO_SCREEN=0x30"
set "EVENTS=EventID=16 or EventID=20 or EventID=27 or EventID=41 or EventID=42 or EventID=107 or EventID=1001"

if /i "%~1"=="result" goto result
if /i not "%~1"=="on" if /i not "%~1"=="off" if /i not "%~1"=="collect" if /i not "%~1"=="codes" if /i not "%~1"=="nocodes" goto usage

net session >nul 2>&1
if errorlevel 1 (
  echo This needs an administrator window. Nothing was changed.
  exit /b 1
)

if /i "%~1"=="collect" goto collect
if /i "%~1"=="codes" goto codes
if /i "%~1"=="nocodes" goto codes

set "CURRENT="
for /f "tokens=3" %%V in ('reg query "%KEY%" /v %NAME% 2^>nul ^| findstr /i "%NAME%"') do set "CURRENT=%%V"
if not defined CURRENT goto change
if /i "%CURRENT%"=="0x0" goto change
if /i "%CURRENT%"=="%RESET_AFTER_HIBERNATE%" goto change
echo %NAME% is already %CURRENT%, which this script did not set. Nothing was changed.
exit /b 1

:change
if /i "%~1"=="off" goto off
reg add "%KEY%" /v %NAME% /t REG_DWORD /d %RESET_AFTER_HIBERNATE% /f >nul
if errorlevel 1 goto failed
echo Set. Now:
echo   1. Restart Windows once.
echo   2. Save your work, type some text in Notepad and leave it open.
echo   3. Run: shutdown /h
echo   4. The phone should restart by itself. If the text is still there, resuming works.
echo   5. Run: munch-hibernate-test.cmd result
exit /b 0

:off
if not defined CURRENT (
  echo The setting is not there. Nothing was changed.
  exit /b 0
)
reg delete "%KEY%" /v %NAME% /f >nul
if errorlevel 1 goto failed
echo Removed. Restart Windows once.
exit /b 0

:result
reg query "%KEY%" /v %NAME% 2>nul
wevtutil qe System /c:20 /rd:true /f:text /q:"*[System[(%EVENTS%)]]"
exit /b %errorlevel%

:codes
set "RESUME="
for /f "tokens=2" %%V in ('bcdedit /enum {current} /v ^| findstr /b /i "resumeobject"') do set "RESUME=%%V"
if not defined RESUME (
  echo Windows has no resume entry in its boot settings. Nothing was changed.
  exit /b 1
)
if /i "%~1"=="nocodes" goto nocodes
bcdedit /set %RESUME% %LOG_CONTROL% %LOG_TO_SCREEN%
if errorlevel 1 goto failed
echo The resume entry now has this value. It should be 48 or 0x30:
bcdedit /enum %RESUME% /v | findstr /i "15000081 logcontrol"
echo Hibernate again and film the screen from the restart until Windows appears.
exit /b 0

:nocodes
bcdedit /deletevalue %RESUME% %LOG_CONTROL%
if errorlevel 1 goto failed
exit /b 0

:collect
set "OUT=%~dp0munch-resume"
set "ZIP=%~dp0munch-resume.zip"
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OUT%" (
  echo Cannot write to %OUT%.
  exit /b 1
)
copy /y "%SystemRoot%\System32\winresume.efi" "%OUT%" >nul || echo winresume.efi: not copied
copy /y "%SystemRoot%\Boot\EFI\bootmgfw.efi" "%OUT%" >nul || echo bootmgfw.efi: not copied
bcdedit /enum all /v > "%OUT%\bcd.txt" 2>&1
powercfg /a > "%OUT%\powercfg.txt" 2>&1
dir /a "%SystemDrive%\hiberfil.sys" > "%OUT%\hiberfil.txt" 2>&1
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Power" > "%OUT%\power.txt" 2>&1
reg query "HKLM\SYSTEM\CurrentControlSet\Control\CrashControl" > "%OUT%\crashcontrol.txt" 2>&1
wevtutil qe System /c:3 /rd:true /f:xml /q:"*[System[(EventID=41)]]" > "%OUT%\event41.txt" 2>&1
tar -a -c -f "%ZIP%" -C "%OUT%" .
if errorlevel 1 (
  echo Could not make the zip file. The files are in %OUT%.
  exit /b 1
)
echo Saved: %ZIP%
exit /b 0

:failed
echo Windows refused the change.
exit /b 1

:usage
echo Usage: munch-hibernate-test.cmd on ^| off ^| result ^| codes ^| nocodes ^| collect
exit /b 2
