@echo off
rem Builds build\test\plugin_preview.exe (needs build.cmd to have run once: build\imgui.lib, plugin DLLs).
rem Usage: tests\plugin_preview.cmd <plugin id> <out.png> [--scale 1.5 --w 1920 --h 1080 --set key=value ...]
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsamd64_x86.bat"
if not exist "%VCVARS%" (echo MSVC not found & exit /b 1)
call "%VCVARS%" >nul 2>nul || exit /b 1
cd /d "%~dp0.."
if not exist build\test\pp mkdir build\test\pp
set "DEFS=/DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS"
cl /nologo /c /O2 /MT /W4 /WX /EHsc /std:c++17 /utf-8 %DEFS% /Iinclude /Isrc /Iui-core\include /Ithird_party\imgui /Fo"build\test\pp\\" ui-core\src\ui_style.cpp ui-core\src\ui_menu.cpp ui-core\src\ui_bar.cpp src\host\ui\ui_blur.cpp tests\plugin_preview.cpp || exit /b 1
link /nologo /MACHINE:X86 /OUT:build\test\plugin_preview.exe build\test\pp\*.obj build\imgui.lib d3d9.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib || exit /b 1
if "%~1"=="" exit /b 0
set "ID=%~1"
set "OUT=%~2"
shift
shift
build\test\plugin_preview.exe dist\legacy\horizon\plugins\%ID%\%ID%.dll "%OUT%" %1 %2 %3 %4 %5 %6 %7 %8 %9
exit /b %errorlevel%
