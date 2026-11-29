@echo off
rem Build WebpThumb.dll: a standalone WebP thumbnail provider for Windows Explorer.
rem It is NOT part of PhotoLite.exe - Explorer loads this DLL into its own process.
rem
rem Requires: MinGW g++ (see photo-lite\build.bat) and third_party\libwebp\libwebpdec.a
rem (built by tools\build-libwebp.bat, which this script calls if the archive is missing).
rem
rem Output: thumb\bin\WebpThumb.dll
setlocal
cd /d "%~dp0\.."

rem MinGW-w64: %%MINGW%% first, then PATH, then the default install location.
if not defined MINGW for %%P in (g++.exe) do if not "%%~$PATH:P"=="" set "MINGW=%%~dp$PATH:P"
if not defined MINGW if exist "C:\Programming\mingw64\bin\g++.exe" set "MINGW=C:\Programming\mingw64\bin"
if not defined MINGW (
  echo BUILD FAILED: MinGW-w64 g++ not found. Set MINGW or add it to PATH.
  exit /b 1
)
if "%MINGW:~-1%"=="\" set "MINGW=%MINGW:~0,-1%"
set GCC=%MINGW%\g++.exe

if not exist third_party\libwebp\libwebpdec.a (
  echo libwebpdec.a missing, building it first...
  call tools\build-libwebp.bat
  if errorlevel 1 exit /b 1
)

if not exist thumb\bin mkdir thumb\bin

rem -shared builds the DLL; -static pulls libstdc++/libgcc in so the DLL has no
rem runtime dependencies of its own (Explorer must be able to load it anywhere).
rem -s strips symbols, --gc-sections drops unused decoder paths.
"%GCC%" -std=c++17 -O2 -shared -static -static-libgcc -static-libstdc++ ^
  -D_WIN32_WINNT=0x0A00 ^
  -o thumb\bin\WebpThumb.dll ^
  thumb\src\webpthumb.cpp ^
  -Ithird_party\libwebp\src ^
  third_party\libwebp\libwebpdec.a ^
  -lole32 -luuid -lgdi32 -lkernel32 -luser32 ^
  -Wl,--gc-sections -s

if errorlevel 1 (
  echo BUILD FAILED
  exit /b 1
)

for %%F in (thumb\bin\WebpThumb.dll) do echo WebpThumb.dll: %%~zF bytes
exit /b 0
