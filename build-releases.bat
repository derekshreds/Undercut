@echo off
REM Undercut - every release package this PC makes:
REM   the signed Windows x64 and ARM64 zips and the Linux x64 tarball (built in Docker Desktop).
REM The Mac makes the rest with build-releases.sh. Double-click to run.
REM Installs any missing build tools with winget. Output: out\release\<version>\
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-windows.ps1" -Linux
set RESULT=%ERRORLEVEL%
if not defined UNDERCUT_NO_PAUSE pause
exit /b %RESULT%
