@echo off
rem Backward-compatible entry point; the dedicated builder never flashes USB.
call "%~dp0BUILD_ISO.bat" %*
exit /b %ERRORLEVEL%
