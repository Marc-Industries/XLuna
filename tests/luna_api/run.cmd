@echo off
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if exist "%VCVARS%" goto :have_vcvars
echo VCVARS not found
exit /b 1
:have_vcvars
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1
set "ROOT=%~dp0..\.."
set "TMPOUT=%TEMP%\xluna_api_test_%RANDOM%%RANDOM%"
mkdir "%TMPOUT%"
cl /nologo /W3 /EHsc /O2 /D _CRT_SECURE_NO_WARNINGS /I "%~dp0shim" /I "%ROOT%\src" /Fo"%TMPOUT%\\" /Fe"%TMPOUT%\luna_api_test.exe" "%~dp0luna_api_test.cpp" "%ROOT%\src\luna_api.cpp" "%ROOT%\src\json.cpp"
if errorlevel 1 goto :build_fail
"%TMPOUT%\luna_api_test.exe"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%TMPOUT%"
exit /b %RC%
:build_fail
rmdir /s /q "%TMPOUT%"
echo TEST BUILD FAILED
exit /b 1
