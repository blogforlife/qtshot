@echo off
setlocal EnableExtensions
rem ============================================================================
rem QtShot Windows deployment helper - DRAFT, not yet validated end to end.
rem
rem Usage: deploy.cmd <path-to-QtShot.exe> <empty-or-new-staging-dir>
rem Environment: QTDIR (default: D:\MyData\toolchains\Qt\6.8.3\msvc2022_64)
rem
rem The script stages a minimal Qt runtime:
rem   Qt6Core / Qt6Gui / Qt6Widgets / Qt6Sql + platforms/styles/imageformats
rem   plugins + sqldrivers\qsqlite.dll. Unused SQL drivers and forbidden modules
rem   (Qt6Network, Quick/Qml/WebEngine, ...) are removed and re-checked.
rem It never deletes a directory tree: staging must be new or empty.
rem ============================================================================

if "%~1"=="" goto :usage
if "%~2"=="" goto :usage

set "EXE=%~f1"
set "STAGE=%~f2"
if not defined QTDIR set "QTDIR=D:\MyData\toolchains\Qt\6.8.3\msvc2022_64"
set "WINDEPLOYQT=%QTDIR%\bin\windeployqt.exe"

if not exist "%EXE%" (
    echo [QtShot] ERROR: executable not found: "%EXE%"
    echo Build the application first, e.g. scripts\build.cmd --target qtshot_app
    exit /b 1
)
if not exist "%WINDEPLOYQT%" (
    echo [QtShot] ERROR: windeployqt not found: "%WINDEPLOYQT%"
    echo Set QTDIR to the Qt 6.8.3 msvc2022_64 kit directory and retry.
    exit /b 1
)

rem --- Staging directory must be new or completely empty --------------------
set "NOTEMPTY="
if exist "%STAGE%" (
    for /f "delims=" %%A in ('dir /b /a "%STAGE%" 2^>nul') do set "NOTEMPTY=1"
    if defined NOTEMPTY (
        echo [QtShot] ERROR: staging directory is not empty: "%STAGE%"
        echo Use a fresh directory, or empty it manually first. Nothing was changed.
        exit /b 1
    )
) else (
    mkdir "%STAGE%" >nul 2>&1
    if errorlevel 1 (
        echo [QtShot] ERROR: cannot create staging directory: "%STAGE%"
        exit /b 1
    )
)

copy /y "%EXE%" "%STAGE%\QtShot.exe" >nul
if errorlevel 1 (
    echo [QtShot] ERROR: cannot copy "%EXE%" into the staging directory.
    exit /b 1
)

echo [QtShot] Running windeployqt...
"%WINDEPLOYQT%" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-quick-import --compiler-runtime --dir "%STAGE%" "%STAGE%\QtShot.exe"
if errorlevel 1 (
    echo [QtShot] ERROR: windeployqt failed. Fix the deployment error above and retry.
    echo If your windeployqt does not support --compiler-runtime, remove that switch
    echo and ship the VC++ 2015-2022 x64 runtime separately.
    exit /b 1
)

rem --- SQLite driver is required; drop every other SQL driver -----------------
if not exist "%STAGE%\sqldrivers\qsqlite.dll" (
    echo [QtShot] ERROR: sqldrivers\qsqlite.dll was not deployed.
    echo The application uses QSQLITE and cannot start or load pins without it.
    exit /b 1
)
for %%F in (qsqlodbc.dll qsqlpsql.dll qsqlmimer.dll qsqloci.dll qsqldb2.dll) do (
    if exist "%STAGE%\sqldrivers\%%F" (
        echo [QtShot] Removing unused SQL driver: %%F
        del /f /q "%STAGE%\sqldrivers\%%F" >nul 2>&1
    )
)

rem --- Remove unused Qt modules that must not ship --------------------------
for %%F in (Qt6Network.dll Qt6Quick.dll Qt6Qml.dll Qt6QuickWidgets.dll Qt6QuickControls2.dll Qt6QmlModels.dll Qt6QmlWorkerScript.dll Qt6WebChannel.dll Qt6WebEngineCore.dll Qt6WebEngineWidgets.dll Qt6WebEngineQuick.dll Qt6Multimedia.dll Qt6Pdf.dll) do (
    if exist "%STAGE%\%%F" (
        echo [QtShot] Removing unused module: %%F
        del /f /q "%STAGE%\%%F" >nul 2>&1
    )
)

rem --- Hard failure if a forbidden core module is still present --------------
for %%F in (Qt6Network.dll Qt6Quick.dll Qt6Qml.dll Qt6WebEngineCore.dll Qt6WebEngineWidgets.dll) do (
    if exist "%STAGE%\%%F" (
        echo [QtShot] ERROR: forbidden module still present: "%STAGE%\%%F"
        echo It may be locked by a running process. Deployment aborted.
        exit /b 1
    )
)
if exist "%STAGE%\sqldrivers\qsqlodbc.dll" (
    echo [QtShot] ERROR: failed to remove sqldrivers\qsqlodbc.dll
    exit /b 1
)

rem --- Soft diagnostics ------------------------------------------------------
if not exist "%STAGE%\Qt6Core.dll" echo [QtShot] WARNING: Qt6Core.dll missing from staging.
if not exist "%STAGE%\Qt6Gui.dll" echo [QtShot] WARNING: Qt6Gui.dll missing from staging.
if not exist "%STAGE%\Qt6Widgets.dll" echo [QtShot] WARNING: Qt6Widgets.dll missing from staging.
if not exist "%STAGE%\Qt6Sql.dll" echo [QtShot] WARNING: Qt6Sql.dll missing from staging.
if not exist "%STAGE%\platforms\qwindows.dll" echo [QtShot] WARNING: platforms\qwindows.dll missing from staging.
if not exist "%STAGE%\vcruntime140.dll" echo [QtShot] WARNING: vcruntime140.dll not found; install VC++ 2015-2022 x64 Redistributable or copy the MSVC runtime DLLs.

echo [QtShot] Deployment finished: "%STAGE%"
echo [QtShot] Next: copy LICENSE / NOTICE into the staging directory, verify the
echo [QtShot] import table with dumpbin, then compile packaging\windows\QtShot.iss.
exit /b 0

:usage
echo Usage: deploy.cmd ^<path-to-QtShot.exe^> ^<empty-or-new-staging-dir^>
echo Example: deploy.cmd build-a\bin\QtShot.exe dist\QtShot
exit /b 2
