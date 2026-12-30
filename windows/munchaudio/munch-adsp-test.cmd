@echo off
rem Plays a short quiet tune: three notes on the top speaker, three on the bottom one, one on both.  See README.md.
rem Needs adsp.mdt and adsp.b00... from the phone's own Android in a folder "adsp" next to this file.
rem Run from an administrator window.
setlocal
set "HERE=%~dp0"
set "WORK=C:\munch-audio"
set "TOOL=munchadsp"
set "LOG=%SystemRoot%\Temp\munch-audio.log"

net session >nul 2>&1
if errorlevel 1 (
  echo This needs an administrator window. Nothing was done.
  exit /b 1
)
if not exist "%HERE%adsp\adsp.mdt" (
  echo adsp\adsp.mdt is missing. Nothing was done.
  exit /b 1
)
sc stop %TOOL% >nul 2>&1
sc delete %TOOL% >nul 2>&1
if not exist "%WORK%\adsp" mkdir "%WORK%\adsp"
copy /y /b "%HERE%adsp\adsp.*" "%WORK%\adsp\" >nul
if errorlevel 1 goto not_ready
copy /y /b "%HERE%%TOOL%.sys" "%WORK%\%TOOL%.sys" >nul
if errorlevel 1 goto not_ready
if exist "%LOG%" del "%LOG%"
sc create %TOOL% type= kernel start= demand binPath= "%WORK%\%TOOL%.sys" >nul
if errorlevel 1 goto not_ready
powershell -NoProfile -Command "Write-VolumeCache -DriveLetter C"

echo Listen now: three quiet notes from the top speaker, three from the bottom one, then one from both.
sc start %TOOL%
if errorlevel 1 (
  echo Windows did not start the test driver.
  sc delete %TOOL% >nul
  exit /b 1
)
rem The driver cannot write its log while something else reads it, so give it time first.
timeout /t 6 /nobreak >nul
rem Stopping waits until the test has shut the audio processor down.
sc stop %TOOL% >nul
for /l %%I in (1,1,30) do (
  findstr /c:"result: finished" "%LOG%" >nul 2>&1 && goto done
  timeout /t 1 /nobreak >nul
)
:done
sc delete %TOOL% >nul
copy /y /b "%LOG%" "%HERE%munch-audio.log" >nul
echo.
type "%LOG%"
exit /b 0

:not_ready
echo The test could not be prepared. Nothing was started.
exit /b 1
