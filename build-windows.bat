@echo off
REM Undercut - Windows release. Double-click, or run from a command prompt with options:
REM   build-windows.bat [-Arch x64^|ARM64^|all] [-Linux] [-LinuxOnly] [-SkipTests] [-NoSign] [-NoInstall]
REM Installs missing build tools with winget. See build-windows.ps1 for details.
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-windows.ps1" %*
set RESULT=%ERRORLEVEL%
if not defined UNDERCUT_NO_PAUSE pause
exit /b %RESULT%
