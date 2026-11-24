@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

set MINGW=C:\Programming\mingw64\bin
set CXX=%MINGW%\g++.exe
set RC=%MINGW%\windres.exe

if not exist build mkdir build
if not exist bin mkdir bin

set CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -ffunction-sections -fdata-sections
set LDFLAGS=-mwindows -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s
set LIBS=-ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -lshell32 -lshlwapi -lcomdlg32 -luser32 -lgdi32 -ladvapi32

echo [1/2] 编译资源
"%RC%" -I res -i res\app.rc -o build\app.res.o
if errorlevel 1 goto :err

echo [2/2] 编译并链接
"%CXX%" %CXXFLAGS% src\main.cpp src\cursors.cpp src\image.cpp src\render.cpp src\selftest.cpp src\ui.cpp src\theme.cpp src\mip.cpp build\app.res.o -o bin\PhotoLite.exe %LDFLAGS% %LIBS%
if errorlevel 1 goto :err

echo.
echo 构建成功: bin\PhotoLite.exe
for %%F in (bin\PhotoLite.exe) do echo 体积: %%~zF 字节
exit /b 0

:err
echo.
echo *** 构建失败 ***
exit /b 1
