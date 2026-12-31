@echo off
setlocal
rem MSVC with a Chinese UI prints UTF-8 /showIncludes text. Under the default
rem CP936 console CMake records a garbled msvc_deps_prefix in rules.ninja, so
rem Ninja never tracks header dependencies. UTF-8 console makes incremental
rem builds correct (verified with `ninja -t deps`, which then lists headers).
chcp 65001 >nul
set "ROOT=%~dp0.."
set "QT=D:\MyData\toolchains\Qt\6.8.3\msvc2022_64"
set "VS=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not defined QTSHOT_BUILD_DIR set "QTSHOT_BUILD_DIR=%ROOT%\build"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
  echo [QtShot] Failed to initialize the Visual Studio 2022 x64 environment.
  exit /b 1
)
set "PATH=%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%QT%\bin;%PATH%"
cmake -S "%ROOT%" -B "%QTSHOT_BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QT%"
if errorlevel 1 exit /b 1
cmake --build "%QTSHOT_BUILD_DIR%" %*
exit /b %ERRORLEVEL%
