@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set OUTDIR=%TEMP%\xluna_webrtc_tests
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
cl /nologo /EHsc /W3 /I"%~dp0..\..\src" /Fe"%OUTDIR%\sdp_test.exe" /Fo"%OUTDIR%\\" "%~dp0sdp_test.cpp" "%~dp0..\..\src\sdp.cpp"
if errorlevel 1 exit /b 1
"%OUTDIR%\sdp_test.exe"
if errorlevel 1 exit /b 1
echo TESTS OK
