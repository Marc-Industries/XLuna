@echo off
setlocal
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
	echo MISSING vcvars64.bat
	exit /b 1
)
call "%VCVARS%" >nul
set "ROOT=%~dp0..\.."
set "TMPOUT=%TEMP%\xluna_input_test_%RANDOM%%RANDOM%"
mkdir "%TMPOUT%"
cl /nologo /W3 /EHsc /O2 /I "%~dp0shim" /I "%ROOT%\src" /Fe:"%TMPOUT%\luna_input_test.exe" /Fo:"%TMPOUT%\\" "%ROOT%\src\luna_input.cpp" "%~dp0luna_input_test.cpp"
if errorlevel 1 (
	rmdir /s /q "%TMPOUT%"
	echo TEST BUILD FAILED
	exit /b 1
)
"%TMPOUT%\luna_input_test.exe"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%TMPOUT%"
if not "%RC%"=="0" (
	echo TEST RUN FAILED
	exit /b 1
)
exit /b 0
