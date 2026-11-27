@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

set MINGW=C:\Programming\mingw64\bin
set CXX=%MINGW%\g++.exe
set RC=%MINGW%\windres.exe

if not exist build mkdir build
if not exist bin mkdir bin

set CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Ithird_party\libwebp\src -ffunction-sections -fdata-sections
set LDFLAGS=-mwindows -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s
set LIBS=-ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -lshell32 -lshlwapi -lcomdlg32 -luser32 -lgdi32 -ladvapi32

rem libwebp decoder: build once (sources in third_party\libwebp, product not in repo)
if not exist third_party\libwebp\libwebpdec.a (call tools\build-libwebp.bat || goto :err)

echo [1/2] 编译资源
"%RC%" -I res -i res\app.rc -o build\app.res.o
if errorlevel 1 goto :err

echo [2/2] 编译并链接
"%CXX%" %CXXFLAGS% src\main.cpp src\cursors.cpp src\image.cpp src\animation.cpp src\render.cpp src\selftest.cpp src\ui.cpp src\theme.cpp src\mip.cpp src\pixels.cpp src\clipboard.cpp src\webp.cpp build\app.res.o -o bin\PhotoLite.exe %LDFLAGS% %LIBS% third_party\libwebp\libwebpdec.a
if errorlevel 1 goto :err

echo.
echo 构建成功: bin\PhotoLite.exe
for %%F in (bin\PhotoLite.exe) do echo 体积: %%~zF 字节

rem --- 完整性级别自检 -------------------------------------------------------
rem 低完整性(Low IL)进程无法让 shell 拉起中完整性的宿主进程，
rem 症状是「打开方式…」卡十几秒后报 0x80080005 (CO_E_SERVER_EXEC_FAILURE)。
rem exe 的标签继承自所在目录，所以目录也必须修。
set "IL_STR="
for /f "delims=" %%L in ('icacls bin\PhotoLite.exe ^| findstr /c:"Mandatory Label"') do set "IL_STR=%%L"
if not defined IL_STR goto :il_done
echo 完整性: %IL_STR%
echo %IL_STR% | findstr /c:"Low Mandatory Level" >nul
if not errorlevel 1 goto :il_low
echo %IL_STR% | findstr /c:"Medium Mandatory Level" >nul
if errorlevel 1 echo 提示: 当前不是 Medium 完整性级别，若系统对话框异常请检查此项。
goto :il_done
:il_low
echo.
echo *** 警告：生成的 exe 运行在 Low 完整性级别 ***
echo     低完整性进程无法调用 shell 的系统对话框，
echo     「打开方式…」会卡十几秒然后报 0x80080005 (CO_E_SERVER_EXEC_FAILURE)。
echo     修复（目录和文件都要改，否则下次编译继承回 Low）：
echo         icacls "%~dp0bin" /setintegritylevel (OI)(CI)M
echo         icacls "%~dp0bin\PhotoLite.exe" /setintegritylevel M
echo.
exit /b 2
:il_done
exit /b 0

:err
echo.
echo *** 构建失败 ***
exit /b 1
