@echo off
setlocal EnableExtensions
set "ROOT=%~dp0.."
set "QT=D:\MyData\toolchains\Qt\6.8.3\msvc2022_64"
if not defined QTSHOT_BUILD_DIR set "QTSHOT_BUILD_DIR=%ROOT%\build"
set "SRC=%QTSHOT_BUILD_DIR%\bin\QtShot.exe"
set "DIST=%ROOT%\dist\QtShot"

if not exist "%SRC%" (
  echo [QtShot] QtShot.exe was not found at "%SRC%". Run scripts\build.cmd first.
  exit /b 1
)
if not exist "%QT%\bin\windeployqt.exe" (
  echo [QtShot] windeployqt.exe was not found under "%QT%\bin".
  exit /b 1
)

rem On managed machines, executables under this workspace may be denied writes
rem to the user's normal TEMP directory. windeployqt needs a writable TEMP;
rem prefer a repo-local directory, while still allowing an explicit override.
if not defined QTSHOT_DEPLOY_TMP set "QTSHOT_DEPLOY_TMP=%ROOT%\build\deploy-tmp"
if not exist "%QTSHOT_DEPLOY_TMP%" mkdir "%QTSHOT_DEPLOY_TMP%" >nul 2>&1
if exist "%QTSHOT_DEPLOY_TMP%" (
  set "TEMP=%QTSHOT_DEPLOY_TMP%"
  set "TMP=%QTSHOT_DEPLOY_TMP%"
)

if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%" || exit /b 1
copy /y "%SRC%" "%DIST%\QtShot.exe" >nul || exit /b 1

"%QT%\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-quick-import --compiler-runtime --dir "%DIST%" "%DIST%\QtShot.exe"
if errorlevel 1 exit /b 1

rem windeployqt also stages optional network/TLS plugins and all SQL drivers.
rem QtShot does not import Qt6Network or Quick, so prune them before verification.
if exist "%DIST%\Qt6Network.dll" del /f /q "%DIST%\Qt6Network.dll" >nul 2>&1
if exist "%DIST%\tls" rmdir /s /q "%DIST%\tls"
if exist "%DIST%\networkinformation" rmdir /s /q "%DIST%\networkinformation"
for %%F in (qsqlmimer.dll qsqlodbc.dll qsqlpsql.dll) do (
  if exist "%DIST%\sqldrivers\%%F" del /f /q "%DIST%\sqldrivers\%%F" >nul 2>&1
)
for %%F in (Qt6Network.dll Qt6Quick.dll Qt6Qml.dll Qt6WebEngineCore.dll Qt6WebEngineWidgets.dll) do (
  if exist "%DIST%\%%F" (
    echo [QtShot] Refusing deployment: unused module remains: %%F
    exit /b 1
  )
)

for %%F in ("platforms\qwindows.dll" "imageformats\qjpeg.dll" "sqldrivers\qsqlite.dll") do (
  if not exist "%DIST%\%%~F" (
    echo [QtShot] Missing deployed runtime component: %%F
    exit /b 1
  )
)
rem --compiler-runtime did not copy the CRT with this Qt kit; stage the six
rem runtime DLLs that the executable and Qt modules import.
for %%F in (MSVCP140.dll MSVCP140_1.dll MSVCP140_2.dll VCRUNTIME140.dll VCRUNTIME140_1.dll CONCRT140.dll) do (
  if not exist "%DIST%\%%F" (
    copy /y "%SystemRoot%\System32\%%F" "%DIST%\%%F" >nul 2>&1
    if errorlevel 1 (
      echo [QtShot] Missing MSVC runtime DLL: %%F. Install the VC++ 2015-2022 x64 Redistributable.
      exit /b 1
    )
  )
)
if exist "%DIST%\Qt6Network.dll" (
  echo [QtShot] Refusing deployment: unused Qt6Network.dll was copied.
  exit /b 1
)

echo [QtShot] Self-contained build is ready at "%DIST%\QtShot.exe".
exit /b 0
