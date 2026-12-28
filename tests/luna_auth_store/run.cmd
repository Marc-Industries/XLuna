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
set "MBED=%ROOT%\deps\mbedtls-2.28.10"
set "TMPOUT=%TEMP%\xluna_auth_store_test_%RANDOM%%RANDOM%"
mkdir "%TMPOUT%"
cl /nologo /c /O2 /TC /D _CRT_SECURE_NO_WARNINGS /D MBEDTLS_CONFIG_FILE=\"mbedtls_test_config.h\" /I "%~dp0shim" /I "%MBED%\include" /Fo"%TMPOUT%\\" "%MBED%\library\gcm.c" "%MBED%\library\aes.c" "%MBED%\library\cipher.c" "%MBED%\library\cipher_wrap.c" "%MBED%\library\constant_time.c" "%MBED%\library\platform_util.c"
if errorlevel 1 goto :build_fail
cl /nologo /W3 /EHsc /O2 /D _CRT_SECURE_NO_WARNINGS /D MBEDTLS_CONFIG_FILE=\"mbedtls_test_config.h\" /I "%~dp0shim" /I "%MBED%\include" /I "%ROOT%\src" /Fo"%TMPOUT%\\" /Fe"%TMPOUT%\luna_auth_store_test.exe" "%~dp0luna_auth_store_test.cpp" "%ROOT%\src\luna_auth_store.cpp" "%ROOT%\src\json.cpp" "%TMPOUT%\gcm.obj" "%TMPOUT%\aes.obj" "%TMPOUT%\cipher.obj" "%TMPOUT%\cipher_wrap.obj" "%TMPOUT%\constant_time.obj" "%TMPOUT%\platform_util.obj"
if errorlevel 1 goto :build_fail
"%TMPOUT%\luna_auth_store_test.exe"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%TMPOUT%"
exit /b %RC%
:build_fail
rmdir /s /q "%TMPOUT%"
echo TEST BUILD FAILED
exit /b 1
