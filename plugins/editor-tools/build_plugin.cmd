@echo off
rem Fragment like plugins\sample\build_plugin.cmd (vcvars x86 set, cwd = repo root, %CXX% set, %IMGUI_CORE% = imgui_core.lib).
rem A test plugin: %ED_OUT% names the output folder, default build\plugins\editor-tools, never dist.
set "PD=plugins\editor-tools"
set "OD=%ED_OUT%"
if "%OD%"=="" set "OD=build\plugins\editor-tools"
if "%IMGUI_CORE%"=="" set "IMGUI_CORE=build\imgui_core.lib"
if not exist "%OD%" mkdir "%OD%"
%CXX% /Fo"%OD%\\" /Fd"%OD%\p.pdb" %PD%\editor_tools.cpp %PD%\editor.cpp %PD%\tools.cpp %PD%\sheet.cpp %PD%\complete.cpp %PD%\area.cpp || exit /b 1
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /MACHINE:X86 /SAFESEH /DYNAMICBASE /NXCOMPAT /OUT:"%OD%\editor-tools.dll" /PDB:"%OD%\editor-tools.pdb" /IMPLIB:"%OD%\editor-tools.lib" "%OD%\editor_tools.obj" "%OD%\editor.obj" "%OD%\tools.obj" "%OD%\sheet.obj" "%OD%\complete.obj" "%OD%\area.obj" "%IMGUI_CORE%" user32.lib kernel32.lib gdi32.lib || exit /b 1
copy /y %PD%\plugin.json "%OD%\plugin.json" >nul || exit /b 1
exit /b 0
