@echo off
setlocal
where pwsh.exe >nul 2>nul
if errorlevel 1 (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Publish-GitHub.ps1"
) else (
    pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Publish-GitHub.ps1"
)
set "BUILD_SETUP_RESULT=%errorlevel%"
echo.
if not "%BUILD_SETUP_RESULT%"=="0" echo GitHub upload failed. See the error above.
pause
exit /b %BUILD_SETUP_RESULT%
