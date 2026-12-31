@echo off
rem Bluetooth headset microphone test.  Connect the headset first.  See munchhfp.c.
rem   munch-headset-test.cmd install   updates the Bluetooth serial port driver; restart Windows afterwards
rem   munch-headset-test.cmd           runs the test: speak, and listen to the headset
rem Run from an administrator window.
setlocal
set "HERE=%~dp0"
set "WORK=C:\munch-hfp"
set "TOOL=munchhfp"
set "LOG=%SystemRoot%\Temp\munch-hfp.log"
set "PORTLOG=%SystemRoot%\Temp\munchuart.log"

net session >nul 2>&1
if errorlevel 1 (
  echo This needs an administrator window. Nothing was done.
  exit /b 1
)
if /i "%~1"=="install" goto install

findstr /c:"call audio filter" "%PORTLOG%" >nul 2>&1
if errorlevel 1 (
  echo The new serial port driver is not running yet. Run "%~nx0 install" and restart Windows first.
  exit /b 1
)
sc stop %TOOL% >nul 2>&1
sc delete %TOOL% >nul 2>&1
if not exist "%WORK%" mkdir "%WORK%"
copy /y /b "%HERE%%TOOL%.sys" "%WORK%\%TOOL%.sys" >nul
if errorlevel 1 goto not_ready
if exist "%LOG%" del "%LOG%"
sc create %TOOL% type= kernel start= demand binPath= "%WORK%\%TOOL%.sys" >nul
if errorlevel 1 goto not_ready
powershell -NoProfile -Command "Write-VolumeCache -DriveLetter C"

echo Put the headset on and keep speaking for half a minute. Do you hear yourself?
sc start %TOOL% >nul
if errorlevel 1 (
  echo Windows did not start the test driver.
  sc delete %TOOL% >nul
  exit /b 1
)
for /l %%I in (1,1,130) do (
  findstr /c:"result: finished" "%LOG%" >nul 2>&1 && goto done
  timeout /t 1 /nobreak >nul
)
:done
sc stop %TOOL% >nul
sc delete %TOOL% >nul
timeout /t 2 /nobreak >nul
type "%LOG%" > "%HERE%headset-log.txt"
echo ---- serial port ---->> "%HERE%headset-log.txt"
type "%PORTLOG%" >> "%HERE%headset-log.txt"
echo.
type "%LOG%"
echo.
echo Please send back: %HERE%headset-log.txt
exit /b 0

:install
certutil -addstore Root "%HERE%munchuart\munchuart-test.cer" >nul
if errorlevel 1 goto not_ready
certutil -addstore TrustedPublisher "%HERE%munchuart\munchuart-test.cer" >nul
if errorlevel 1 goto not_ready
pnputil /add-driver "%HERE%munchuart\munchuart.inf" /install
powershell -NoProfile -Command "Write-VolumeCache -DriveLetter C"
echo.
echo Restart Windows now, connect the headset, then run "%~nx0" without "install".
exit /b 0

:not_ready
echo This could not be prepared. Nothing was started.
exit /b 1
