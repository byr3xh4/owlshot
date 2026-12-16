@echo off
rem Close any running Owlshot so the linker and the Desktop copy are never blocked by a locked exe.
taskkill /f /im Owlshot.exe >nul 2>&1 && ping -n 2 127.0.0.1 >nul
setlocal
set "VSDEV=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat"
if not exist "%VSDEV%" set "VSDEV=%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat"
call "%VSDEV%" -arch=x64 -host_arch=x64 -no_logo || exit /b 1
cd /d "%~dp0"
if not exist build\Owlshot.sln cmake -S . -B build -G "Visual Studio 17 2022" -A x64 || exit /b 1
cmake --build build --config Release -- /nologo /v:minimal || exit /b 1
echo.
echo Built: %~dp0build\Release\Owlshot.exe

rem Headless module checks (no window shown, user config untouched). A failure stops here: nothing is copied.
"%~dp0build\Release\Owlshot.exe" --selftest all
if errorlevel 1 (
    echo SELFTEST FAILED: Desktop copy skipped.
    exit /b 1
)

rem Copy to the user's Desktop (resolves OneDrive / redirected Desktop folders too).
set "DESKTOP="
for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "[Environment]::GetFolderPath('Desktop')"`) do set "DESKTOP=%%D"
if not defined DESKTOP set "DESKTOP=%USERPROFILE%\Desktop"
copy /y "%~dp0build\Release\Owlshot.exe" "%DESKTOP%\Owlshot.exe" >nul
if errorlevel 1 (
    echo WARNING: could not copy to "%DESKTOP%\Owlshot.exe" ^(is Owlshot running? exit it from the tray and rebuild^).
) else (
    echo Copied: %DESKTOP%\Owlshot.exe
    rem Refresh Explorer's icon cache, then start the new build (it rewrites the Start Menu shortcut + AUMID).
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\refresh_shell.ps1" -Exe "%DESKTOP%\Owlshot.exe"
    rem ShellExecute: the app must not inherit this console's handles (a piped build would never finish)
    powershell -NoProfile -Command "Start-Process -FilePath '%DESKTOP%\Owlshot.exe' -ArgumentList '--tray'"
    echo Started in tray: %DESKTOP%\Owlshot.exe
)
