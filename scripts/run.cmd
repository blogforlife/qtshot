@echo off
setlocal
set "ROOT=%~dp0.."
set "QT=D:\MyData\toolchains\Qt\6.8.3\msvc2022_64"
if not defined QTSHOT_BUILD_DIR set "QTSHOT_BUILD_DIR=%ROOT%\build"
if not exist "%QTSHOT_BUILD_DIR%\bin\QtShot.exe" (
  echo [QtShot] Build output not found. Run scripts\build.cmd first.
  exit /b 1
)
set "PATH=%QT%\bin;%PATH%"
start "" "%QTSHOT_BUILD_DIR%\bin\QtShot.exe" %*
exit /b 0
