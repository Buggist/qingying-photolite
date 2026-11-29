@echo off
rem Build a decode-only libwebp static library with MinGW gcc.
rem Sources are vendored in third_party\libwebp\src (dec, dsp, utils, demux only - no encoder).
rem Output: third_party\libwebp\libwebpdec.a  (not kept in the repo; rebuild anytime)
setlocal
cd /d "%~dp0\.."

rem MinGW-w64: %%MINGW%% first, then PATH, then the default install location.
if not defined MINGW for %%P in (gcc.exe) do if not "%%~$PATH:P"=="" set "MINGW=%%~dp$PATH:P"
if not defined MINGW if exist "C:\Programming\mingw64\bin\gcc.exe" set "MINGW=C:\Programming\mingw64\bin"
if not defined MINGW (
  echo BUILD FAILED: MinGW-w64 gcc not found. Set MINGW or add it to PATH.
  exit /b 1
)
if "%MINGW:~-1%"=="\" set "MINGW=%MINGW:~0,-1%"
set GCC=%MINGW%\gcc.exe
set AR=%MINGW%\ar.exe
set SRC=third_party\libwebp\src
set OBJ=build\libwebp\obj

if not exist "%OBJ%" mkdir "%OBJ%"
del /q "%OBJ%\*.o" 2>nul

rem -O2 optimized, -w silences third-party warnings.
rem WEBP_USE_THREAD is intentionally NOT defined, so thread_utils.c uses the
rem no-op stub and we pull in no extra dependencies.
set CFLAGS=-O2 -w -Ithird_party\libwebp -I%SRC% -D_WIN32_WINNT=0x0A00

for %%D in (dec dsp utils demux) do (
  for %%F in ("%SRC%\%%D\*.c") do (
    "%GCC%" %CFLAGS% -c "%%F" -o "%OBJ%\%%~nF.o"
    if errorlevel 1 (
      echo BUILD FAILED: %%F
      exit /b 1
    )
  )
)

if exist third_party\libwebp\libwebpdec.a del /q third_party\libwebp\libwebpdec.a
"%AR%" rcs third_party\libwebp\libwebpdec.a "%OBJ%\*.o"
if errorlevel 1 (
  echo ARCHIVE FAILED
  exit /b 1
)

for %%F in (third_party\libwebp\libwebpdec.a) do echo libwebpdec.a: %%~zF bytes
exit /b 0
