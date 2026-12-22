@echo off
rem Opens the setup page (scripts\setup.py). Installs Python first if it is missing.
setlocal
cd /d "%~dp0"
title Pokemon XD setup

call :find_python
if not defined PY (
  echo Setup needs Python 3.11 or newer, which was not found.
  where winget >nul 2>nul
  if errorlevel 1 (
    echo Install it from https://www.python.org/downloads/ and open this file again.
    pause
    exit /b 1
  )
  choice /m "Install Python 3.13 now"
  if errorlevel 2 exit /b 1
  winget install --exact --id Python.Python.3.13 --accept-source-agreements --accept-package-agreements
  call :find_python
)
if not defined PY (
  echo Python is still not found. Open this file again after installing it.
  pause
  exit /b 1
)

%PY% scripts\setup.py %*
if errorlevel 1 (
  echo.
  echo Setup stopped. Read the message above.
  pause
  exit /b 1
)
exit /b 0

rem Each candidate must run: the "python" on a new PC only opens the Microsoft Store.
:find_python
set "PY="
for %%P in ("py -3" "python" "python3") do if not defined PY (
  %%~P -c "import sys; sys.exit(sys.version_info < (3, 11))" >nul 2>nul && set "PY=%%~P"
)
for %%V in (313 314 312 311) do if not defined PY (
  if exist "%LOCALAPPDATA%\Programs\Python\Python%%V\python.exe" set PY="%LOCALAPPDATA%\Programs\Python\Python%%V\python.exe"
)
exit /b 0
