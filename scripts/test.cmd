@echo off
setlocal
set "ROOT=%~dp0.."
set "QT=D:\MyData\toolchains\Qt\6.8.3\msvc2022_64"
set "CTEST=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
if not defined QTSHOT_BUILD_DIR set "QTSHOT_BUILD_DIR=%ROOT%\build"
rem QTemporaryDir must be able to write here; the host TEMP may be ACL-restricted.
set "TEMP=%QTSHOT_BUILD_DIR%\test-temp"
set "TMP=%QTSHOT_BUILD_DIR%\test-temp"
if not exist "%TEMP%" mkdir "%TEMP%"
set "PATH=%QT%\bin;%PATH%"
"%CTEST%" --test-dir "%QTSHOT_BUILD_DIR%" --output-on-failure %*
exit /b %ERRORLEVEL%
