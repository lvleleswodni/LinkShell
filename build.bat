@echo off
setlocal
cd /d "%~dp0"

set MINGW=D:\Dev_Env\mingw64\bin
set CC=%MINGW%\g++.exe
set GCC=%MINGW%\gcc.exe
set WR=%MINGW%\windres.exe

if not exist build mkdir build
if not exist build\lzma mkdir build\lzma
if not exist dist mkdir dist

set BASEFLAGS=-DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00
set OPTFLAGS=-Os -s -ffunction-sections -fdata-sections -Wl,--gc-sections
set INCLUDES=-Ithird_party/lzma -Isrc/common

rem 1) build optional Explorer shell extension DLL
%CC% -std=c++17 -shared %OPTFLAGS% -static -static-libgcc -static-libstdc++ %BASEFLAGS% %INCLUDES% -Isrc/shellext src/common/win_path.cpp src/common/link_core.cpp src/shellext/dllmain.cpp src/shellext/context_menu.cpp -o build\LinkShellExt.dll src\shellext\shellext.def -lshell32 -lole32 -luuid -ladvapi32 -luser32 -lkernel32
if errorlevel 1 goto :err

rem 2) compress DLL with LZMA
third_party\lzma\lzma.exe e build\LinkShellExt.dll build\lzma\LinkShellExt.dll.lzma
if errorlevel 1 goto :err

rem 3) compile resources (UTF-8, manifest and compressed DLL embedded)
pushd src\app
"%WR%" --codepage=65001 -O coff -i app.rc -o ..\..\build\res.o
set RESERR=%errorlevel%
popd
if not "%RESERR%"=="0" goto :err

rem 4) compile LZMA decoder
"%GCC%" -c -Os -Ithird_party/lzma third_party/lzma/LzmaDec.c -o build\LzmaDec.o
if errorlevel 1 goto :err

rem 5) build main executable (single file, static, stripped)
%CC% -std=c++17 %OPTFLAGS% -static -static-libgcc -static-libstdc++ -municode -mwindows -specs=src/app/no-default-manifest.specs %BASEFLAGS% %INCLUDES% -Isrc/app src/common/win_path.cpp src/common/link_core.cpp src/common/tree_ops.cpp src/common/config.cpp src/common/privilege.cpp src/app/main.cpp src/app/page_handlers.cpp src/app/cli.cpp third_party/lzma/lzma_resource.cpp build/LzmaDec.o build/res.o -o dist\LinkShell.exe -lcomctl32 -lcomdlg32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lole32 -luuid
if errorlevel 1 goto :err

echo [OK] dist\LinkShell.exe
exit /b 0

:err
echo [FAIL] build failed
exit /b 1
