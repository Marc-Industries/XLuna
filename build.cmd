@echo off
rem Builds XLuna.xex with the Xbox 360 SDK's command line tools (same setup as hiddriver360's build.cmd).
rem The Jul12 TechPreview compiler is used because it ships its own CRT headers and libraries.
rem mbedTLS is built from the official 2.28.10 LTS release in deps\ (see tools\fetch_deps.cmd), compiled as C89.
setlocal
if "%XDK%"=="" set "XDK=A:\Programmi\Microsoft Xbox 360 SDK"
set "TP=%XDK%\TechPreview\Jul12Compiler"
set "PATH=%TP%\bin\win32;%XDK%\bin\win32;%PATH%"
set "INCLUDE=%TP%\include\xbox;%XDK%\include\xbox"
set "LIB=%TP%\lib\xbox;%XDK%\lib\xbox"

set "ROOT=%~dp0"
set "SRC=%ROOT%src"
set "MBED=%ROOT%deps\mbedtls-2.28.10"
set "OUT=%ROOT%build"
set "FFMPEG=%ROOT%deps\XBMC-360\libraries\ffmpeg"
set "OPUS=%ROOT%deps\opus-1.5.2"
if "%XLUNA_DEVELOPER_OPTIONS%"=="" set "XLUNA_DEVELOPER_OPTIONS=0"
if not exist "%MBED%\library\ssl_tls.c" (echo mbedTLS missing, run tools\fetch_deps.cmd & goto :fail)
if not exist "%OUT%\ffmpeg\avcodec.lib" (echo FFmpeg missing, run tools\fetch_deps.cmd and python -I tools\build_ffmpeg.py & goto :fail)
if not exist "%OUT%\ffmpeg\avformat.lib" (echo FFmpeg demuxer missing, run python -I tools\build_ffmpeg.py & goto :fail)
if not exist "%OUT%\opus\opus.lib" (echo libopus missing, run tools\fetch_deps.cmd and python -I tools\build_opus.py & goto :fail)
if not exist "%OUT%\mbedtls-2.28.10" mkdir "%OUT%\mbedtls-2.28.10"
if not exist "%OUT%\obj" mkdir "%OUT%\obj"

set "CFLAGS=/nologo /c /Ox /Oi /GF /Gy /GS- /MT /W1 /Zi /D NDEBUG /D _XBOX /D _MBCS /D XLUNA_DEVELOPER_OPTIONS=%XLUNA_DEVELOPER_OPTIONS%"
set "MBEDDEFS=/D MBEDTLS_USER_CONFIG_FILE=\"mbedtls_user_config.h\" /I "%MBED%\include" /I "%SRC%" /I "%SRC%\shim""

rem mbedTLS only gets rebuilt when its library is missing
if exist "%OUT%\mbedtls-2.28.10.lib" goto :app
echo Building mbedTLS
cl %CFLAGS% /TC %MBEDDEFS% /Fo"%OUT%\mbedtls-2.28.10\\" /Fd"%OUT%\mbedtls-2.28.10\mbedtls.pdb" "%MBED%\library\*.c"
if errorlevel 1 goto :fail
lib /nologo /OUT:"%OUT%\mbedtls-2.28.10.lib" "%OUT%\mbedtls-2.28.10\*.obj"
if errorlevel 1 goto :fail

:app
echo Building XLuna
cl %CFLAGS% /TP /EHsc %MBEDDEFS% /I "%FFMPEG%" /I "%OPUS%\include" /Fo"%OUT%\obj\\" /Fd"%OUT%\obj\XLuna.pdb" "%SRC%\*.cpp"
if errorlevel 1 goto :fail

rem /XEX:NO stops link from running imagexex itself, it needs xex.xml for the InsecureSockets privilege
link /nologo /XEX:NO /DEBUG /RELEASE /OPT:REF /OPT:ICF /OUT:"%OUT%\XLuna.exe" /PDB:"%OUT%\XLuna.pdb" ^
   "%OUT%\obj\*.obj" "%OUT%\mbedtls-2.28.10.lib" ^
   "%OUT%\ffmpeg\avformat.lib" "%OUT%\ffmpeg\avcodec.lib" "%OUT%\ffmpeg\avutil.lib" "%OUT%\ffmpeg\pthreads.lib" "%OUT%\opus\opus.lib" ^
   xapilib.lib xboxkrnl.lib xnet.lib d3d9.lib d3dx9.lib xgraphics.lib xinput2.lib xaudio2.lib xmcore.lib
if errorlevel 1 goto :fail

imagexex /nologo /CONFIG:"%ROOT%xex.xml" /IN:"%OUT%\XLuna.exe" /OUT:"%OUT%\XLuna.xex"
if errorlevel 1 goto :fail

rem imagexex encrypts with the devkit key, retail consoles need the retail key
if exist "%ROOT%tools\xex-retail.ps1" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%tools\xex-retail.ps1" "%OUT%\XLuna.xex"
    if errorlevel 1 (
        echo.
        echo WARNING: Retail conversion failed; the XEX remains devkit-encrypted.
    )
) else (
    echo No local retail conversion tool found; the XEX is devkit-encrypted.
)

echo.
echo Built %OUT%\XLuna.xex
exit /b 0

:fail
echo.
echo BUILD FAILED
exit /b 1
