@echo off
rem ---------------------------------------------------------------------------
rem Build ets2_radio_mod.dll (32 bit Windows / PE32).
rem
rem Requirements: MSYS2 (mingw-w64-i686-gcc) or any MinGW-w64 i686 toolchain
rem on PATH.  From an MSYS2 "MINGW32" shell, simply run: build.bat
rem ---------------------------------------------------------------------------
setlocal EnableDelayedExpansion

cd /d "%~dp0"

set "TARGET_NAME=ets2_radio_mod.dll"
set "OUT_DIR=build"
set "OBJ_DIR=%OUT_DIR%\obj"

if "%~1"=="clean" (
    if exist "%OUT_DIR%" rmdir /s /q "%OUT_DIR%"
    echo cleaned %OUT_DIR%
    exit /b 0
)

rem --- locate a 32 bit compiler ---------------------------------------------
set "CXX="
if not "%CXX%"=="" goto :have_cxx

for %%C in (i686-w64-mingw32-g++.exe mingw32-g++.exe) do (
    if "!CXX!"=="" (
        where %%C >nul 2>nul && set "CXX=%%C"
    )
)

if "!CXX!"=="" (
    where g++.exe >nul 2>nul && set "CXX=g++.exe"
)

:have_cxx
if "!CXX!"=="" (
    echo error: no C++ compiler found on PATH.
    echo        install MSYS2 and run: pacman -S mingw-w64-i686-gcc
    exit /b 1
)

for /f "tokens=*" %%M in ('"!CXX!" -dumpmachine') do set "MACHINE=%%M"
echo !MACHINE! | findstr /i /c:"i686" /c:"i386" >nul
if errorlevel 1 (
    echo error: "!CXX!" targets "!MACHINE!", not a 32 bit i686 target.
    echo        ETS2 1.3.0 needs a win32/x86 DLL.
    exit /b 1
)

if not exist "%OBJ_DIR%" mkdir "%OBJ_DIR%"

set "CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -fno-strict-aliasing -DNDEBUG -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_WIN32_WINNT=0x0600 -Iinclude"
set "LDFLAGS=-shared -static -static-libgcc -static-libstdc++ -Wl,--kill-at -Wl,--nxcompat -Wl,--dynamicbase"
set "LIBS=-ld3d9 -ldsound -ldxguid -lwinmm -lole32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32"

echo compiler : !CXX! (!MACHINE!)
echo building : %TARGET_NAME%

"!CXX!" %CXXFLAGS% -c src\plugin.cpp -o "%OBJ_DIR%\plugin.o"
if errorlevel 1 goto :failed

"!CXX!" %LDFLAGS% "%OBJ_DIR%\plugin.o" -o "%OUT_DIR%\%TARGET_NAME%" %LIBS%
if errorlevel 1 goto :failed

echo.
where objdump >nul 2>nul && objdump -p "%OUT_DIR%\%TARGET_NAME%" | findstr /i "Magic scs_telemetry_init scs_telemetry_shutdown"

echo.
echo done: %OUT_DIR%\%TARGET_NAME%
echo copy it next to the game's executable (or into bin\win_x86\plugins\)
exit /b 0

:failed
echo.
echo BUILD FAILED
exit /b 1
