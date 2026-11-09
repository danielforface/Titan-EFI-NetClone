@echo off
setlocal EnableExtensions

REM Build helper for EDK II (run from this repo OR from edk2 root)
REM Usage:
REM   build.cmd [VS2019|VS2022|GCC5]
REM Env:
REM   EDK2_DIR (optional) - path to your edk2 checkout (default: C:\edk2)

set "TOOLCHAIN=%~1"
if "%TOOLCHAIN%"=="" set "TOOLCHAIN=VS2019"

set "SCRIPT_DIR=%~dp0"
set "PKG_SRC=%SCRIPT_DIR%NetClonePkg"

set "EDK2_DIR=%EDK2_DIR%"
if "%EDK2_DIR%"=="" set "EDK2_DIR=C:\edk2"

if not exist "%EDK2_DIR%\edksetup.bat" (
	echo ERROR: Could not find edksetup.bat under "%EDK2_DIR%".
	echo Set EDK2_DIR to your edk2 root, for example:
	echo   setx EDK2_DIR C:\edk2
	exit /b 1
)

if not exist "%PKG_SRC%\NetClonePkg.dsc" (
	echo ERROR: Could not find NetClonePkg sources at "%PKG_SRC%".
	exit /b 1
)

REM Sync package into edk2 tree so build uses the repo sources
echo Syncing NetClonePkg into %EDK2_DIR% ...
robocopy "%PKG_SRC%" "%EDK2_DIR%\NetClonePkg" /MIR /NFL /NDL /NJH /NJS
set "RC=%ERRORLEVEL%"
if %RC% GEQ 8 (
	echo ERROR: robocopy failed with code %RC%.
	exit /b %RC%
)

pushd "%EDK2_DIR%" >nul
call edksetup.bat

REM Use build.py so this works even when build.exe isn't on PATH
py -3 BaseTools\Source\Python\build\build.py -p NetClonePkg\NetClonePkg.dsc -a X64 -t %TOOLCHAIN%
set "BUILD_RC=%ERRORLEVEL%"
popd >nul

if not "%BUILD_RC%"=="0" exit /b %BUILD_RC%

echo.
echo Built EFI:
echo   %EDK2_DIR%\Build\NetClonePkg\DEBUG_%TOOLCHAIN%\X64\NetCloneApp.efi

REM Convenience copy into repo root
copy /y "%EDK2_DIR%\Build\NetClonePkg\DEBUG_%TOOLCHAIN%\X64\NetCloneApp.efi" "%SCRIPT_DIR%NetCloneApp.efi" >nul
echo Copied to:
echo   %SCRIPT_DIR%NetCloneApp.efi
