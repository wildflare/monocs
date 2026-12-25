@echo off
rem mdv.exe を作る（MSYS2 の MINGW64 の make を呼ぶ）。MSYS2 が C:\msys64 でなければ、環境変数 MSYS2_ROOT で指定する
chcp 65001 >nul
setlocal
if "%MSYS2_ROOT%"=="" set "MSYS2_ROOT=C:\msys64"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    echo MSYS2 が見つかりません: %MSYS2_ROOT%
    exit /b 1
)
set MSYSTEM=MINGW64
set CHERE_INVOKING=1
cd /d "%~dp0"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "make %*"
exit /b %ERRORLEVEL%
