@echo off
setlocal
set "root=%~dp0."
set "python_exe=python"
if exist "%~dp0..\esp8266\python\tools\python.exe" set "python_exe=%~dp0..\esp8266\python\tools\python.exe"
"%python_exe%" -B "%~dp0utils\web_converter\webConverter.py" --repopath "%root%"
set "result=%ERRORLEVEL%"
pause
exit /b %result%
