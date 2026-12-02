@echo off
rem Fetch CEF 75 binaries and rebuild the /MD libcef_dll_wrapper.
rem Usage:  fetch-cef.bat [--SkipWrapper] [--Force] [-Archive <local archive>]
rem Works from any current directory (it cds to the repo root first).
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\fetch-cef.ps1" %*
set EXITCODE=%ERRORLEVEL%
echo.
if not "%EXITCODE%"=="0" (
  echo [fetch-cef] FAILED, exit=%EXITCODE%
) else (
  echo [fetch-cef] DONE
)
pause
exit /b %EXITCODE%
