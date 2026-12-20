@echo off
rem Builds Horizon Client's plugins as OpenTMF plugins (CMakeLists.txt here).
rem   build_opentmf.cmd          Windows x64 (MSVC, with tests) and Android arm64 (NDK, compile and link only)
rem   build_opentmf.cmd x64      only Windows x64
rem   build_opentmf.cmd android  only Android arm64
rem Output: build\otmf-x64\out\<id>\ and build\otmf-android\out\<id>\ (library, plugin.json, icon.png).
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (echo MSVC vcvars64.bat not found & exit /b 1)
call "%VCVARS%" >nul 2>nul || exit /b 1
cd /d "%~dp0..\..\.."
if /i "%~1"=="android" goto android
cmake -S sdk\opentmf\plugins -B build\otmf-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build build\otmf-x64 || exit /b 1
ctest --test-dir build\otmf-x64 --output-on-failure || exit /b 1
if /i "%~1"=="x64" exit /b 0
:android
if not defined ANDROID_NDK if exist "%LOCALAPPDATA%\Android\Sdk\ndk\28.2.13676358" set "ANDROID_NDK=%LOCALAPPDATA%\Android\Sdk\ndk\28.2.13676358"
if not defined ANDROID_NDK (echo no Android NDK: set ANDROID_NDK & exit /b 1)
cmake -S sdk\opentmf\plugins -B build\otmf-android -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="%ANDROID_NDK%\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static || exit /b 1
cmake --build build\otmf-android || exit /b 1
echo opentmf plugins ok
exit /b 0
