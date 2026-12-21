@echo off
rem Builds the native-only Galeforce launcher and its checks for Windows into
rem build\launcher-win with MSVC, CMake and Ninja from Visual Studio.
rem   scripts\build-launcher-win.cmd [test]
rem "test" also runs the launcher unit tests (game_setup, saves, process).
rem VCVARS overrides the Visual Studio environment script.
setlocal
set "ROOT=%~dp0.."
if not defined VCVARS set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (echo Visual Studio environment not found: %VCVARS% & exit /b 1)
call "%VCVARS%" >nul || exit /b 1
set "OUT=%ROOT%\build\launcher-win"
if not exist "%OUT%\build.ninja" (
  cmake -G Ninja -S "%ROOT%\frontend\launcher" -B "%OUT%" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl || exit /b 1
)
cmake --build "%OUT%" || exit /b 1
if /i "%~1"=="test" (
  ctest --test-dir "%OUT%" --output-on-failure || exit /b 1
)
echo Built %OUT%\Galeforce.exe
