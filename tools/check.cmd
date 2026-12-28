@echo off
rem Compile-only check of one or more source files, without touching build\obj (safe to run in parallel).
rem Usage: tools\check.cmd src\luna.cpp [src\other.cpp ...]
setlocal
if "%XDK%"=="" set "XDK=A:\Programmi\Microsoft Xbox 360 SDK"
set "TP=%XDK%\TechPreview\Jul12Compiler"
set "PATH=%TP%\bin\win32;%XDK%\bin\win32;%PATH%"
set "INCLUDE=%TP%\include\xbox;%XDK%\include\xbox"
set "LIB=%TP%\lib\xbox;%XDK%\lib\xbox"
set "ROOT=%~dp0..\"
set "SRC=%ROOT%src"
set "MBED=%ROOT%deps\mbedtls-2.28.10"
set "FFMPEG=%ROOT%deps\XBMC-360\libraries\ffmpeg"
set "OPUS=%ROOT%deps\opus-1.5.2"
set "TMPOUT=%TEMP%\xluna_check_%RANDOM%%RANDOM%"
mkdir "%TMPOUT%"
pushd "%ROOT%"
cl /nologo /c /Ox /GS- /MT /W1 /D NDEBUG /D _XBOX /D _MBCS /TP /EHsc /D MBEDTLS_USER_CONFIG_FILE=\"mbedtls_user_config.h\" /I "%MBED%\include" /I "%SRC%" /I "%SRC%\shim" /I "%FFMPEG%" /I "%OPUS%\include" /Fo"%TMPOUT%\\" %*
set "RC=%ERRORLEVEL%"
popd
rmdir /s /q "%TMPOUT%"
if not "%RC%"=="0" (echo CHECK FAILED & exit /b 1)
echo CHECK OK
exit /b 0
