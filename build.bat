@echo off
setlocal
cd /d "%~dp0"

rem --- MinGW-w64: %MINGW% first, then PATH, then the default install location ---
if not defined MINGW for %%P in (g++.exe) do if not "%%~$PATH:P"=="" set "MINGW=%%~dp$PATH:P"
if not defined MINGW if exist "C:\Programming\mingw64\bin\g++.exe" set "MINGW=C:\Programming\mingw64\bin"
if not defined MINGW (
  echo BUILD FAILED: MinGW-w64 g++ not found.
  echo   Install MinGW-w64, then either add its bin folder to PATH
  echo   or set MINGW=C:\path\to\mingw64\bin before running this script.
  exit /b 1
)
if "%MINGW:~-1%"=="\" set "MINGW=%MINGW:~0,-1%"
set CXX=%MINGW%\g++.exe
set RC=%MINGW%\windres.exe

if not exist build mkdir build
if not exist bin mkdir bin

set CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Ithird_party\libwebp\src -ffunction-sections -fdata-sections
set LDFLAGS=-mwindows -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s
set LIBS=-ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -lshell32 -lshlwapi -lcomdlg32 -luser32 -lgdi32 -ladvapi32

rem libwebp decoder: built once (sources vendored in third_party\libwebp, archive not in the repo)
if not exist third_party\libwebp\libwebpdec.a (call tools\build-libwebp.bat || goto :err)

echo [1/2] compiling resources
"%RC%" -I res -i res\app.rc -o build\app.res.o
if errorlevel 1 goto :err

echo [2/2] compiling and linking
"%CXX%" %CXXFLAGS% src\main.cpp src\cursors.cpp src\image.cpp src\animation.cpp src\render.cpp src\selftest.cpp src\ui.cpp src\theme.cpp src\mip.cpp src\pixels.cpp src\clipboard.cpp src\webp.cpp build\app.res.o -o bin\PhotoLite.exe %LDFLAGS% %LIBS% third_party\libwebp\libwebpdec.a
if errorlevel 1 goto :err

echo.
echo Built: bin\PhotoLite.exe
for %%F in (bin\PhotoLite.exe) do echo Size: %%~zF bytes

rem --- integrity level self-check -------------------------------------------
rem A Low-integrity process cannot let the shell spawn a Medium-integrity host,
rem so "Open with..." hangs for seconds and then fails with 0x80080005.
rem The exe inherits the label from its folder, so the folder must be fixed too.
set "IL_STR="
for /f "delims=" %%L in ('icacls bin\PhotoLite.exe ^| findstr /c:"Mandatory Label"') do set "IL_STR=%%L"
if not defined IL_STR goto :il_done
echo Integrity: %IL_STR%
echo %IL_STR% | findstr /c:"Low Mandatory Level" >nul
if not errorlevel 1 goto :il_low
echo %IL_STR% | findstr /c:"Medium Mandatory Level" >nul
if errorlevel 1 echo Note: not at Medium integrity level. If shell dialogs misbehave, check this first.
goto :il_done
:il_low
echo.
echo *** WARNING: the produced exe runs at Low integrity level ***
echo     A Low-IL process cannot spawn Medium-IL shell hosts, so "Open with..."
echo     hangs and then fails with 0x80080005 (CO_E_SERVER_EXEC_FAILURE).
echo     Fix both the folder and the file, otherwise the next build inherits Low again:
echo         icacls "%~dp0bin" /setintegritylevel (OI)(CI)M
echo         icacls "%~dp0bin\PhotoLite.exe" /setintegritylevel M
echo.
exit /b 2
:il_done
exit /b 0

:err
echo.
echo *** BUILD FAILED ***
exit /b 1
