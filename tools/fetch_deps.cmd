@echo off
rem Downloads the official mbedTLS 2.28.10 LTS release into deps\, checks its SHA-256 (from the release notes) and
rem applies tools\mbedtls-2.28.10-c89.patch. The patch only moves C99 declarations to the top of their function,
rem because the Xbox 360 SDK's C compiler is C89. 2.28 is needed for DTLS-SRTP (WebRTC media keys).
setlocal
set "ROOT=%~dp0.."
set "DEPS=%ROOT%\deps"
if not exist "%DEPS%" mkdir "%DEPS%"
set "ARCHIVE=%DEPS%\mbedtls-2.28.10.tar.bz2"
if not exist "%ARCHIVE%" curl -sSL -o "%ARCHIVE%" https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-2.28.10/mbedtls-2.28.10.tar.bz2
powershell -NoProfile -Command "if ((Get-FileHash '%ARCHIVE%').Hash -ne '19E5B81FDAC0FE22009B9E2BDCD52D7DCAFBF62BC67FC59CF0A76B5B5540D149') { Write-Error 'mbedTLS checksum mismatch'; exit 1 }"
if errorlevel 1 exit /b 1
if exist "%DEPS%\mbedtls-2.28.10" rmdir /s /q "%DEPS%\mbedtls-2.28.10"
rem Windows tar may lack the bzip2 filter; use the isolated system Python fallback.
python -I -c "import tarfile; tarfile.open(r'%ARCHIVE%','r:bz2').extractall(r'%DEPS%')"
if errorlevel 1 exit /b 1
git -C "%ROOT%" apply -p1 --directory=deps/mbedtls-2.28.10 tools/mbedtls-2.28.10-c89.patch
if errorlevel 1 (echo Applying the C89 patch failed & exit /b 1)
echo mbedTLS 2.28.10 in %DEPS%\mbedtls-2.28.10

rem FFmpeg 1.2 converted to C89 with Xbox 360 threading, from XBMC-360 at a fixed commit: only libraries\ffmpeg is
rem checked out. tools\build_ffmpeg.py builds it. LGPL-2.1 (CONFIG_GPL is off).
set "XBMC=%DEPS%\XBMC-360"
set "XBMC_COMMIT=20658be9228c7d433300e498f4fd5804a052a275"
if exist "%XBMC%\libraries\ffmpeg\libavcodec\h264.c" goto :ffmpeg_done
if exist "%XBMC%" rmdir /s /q "%XBMC%"
git init -q "%XBMC%"
git -C "%XBMC%" remote add origin https://github.com/brentdc-nz/XBMC-360.git
git -C "%XBMC%" sparse-checkout set --no-cone /libraries/ffmpeg/
git -C "%XBMC%" fetch -q --depth 1 --filter=blob:none origin %XBMC_COMMIT%
if errorlevel 1 exit /b 1
git -C "%XBMC%" -c advice.detachedHead=false checkout -q FETCH_HEAD
if errorlevel 1 exit /b 1
rem Places new pthreads on hardware threads 4 and 5, so FFmpeg's decoder threads run in parallel
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-pthreads-affinity.patch"
if errorlevel 1 (echo Applying the pthreads patch failed & exit /b 1)
rem Lets XLuna hand out each H.264 picture as soon as it is decoded instead of holding it back for B-frames
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-h264-never-reorder.patch"
if errorlevel 1 (echo Applying the H.264 reorder patch failed & exit /b 1)
rem Hooks XLuna's VMX128 motion compensation (vmx\*.c, built by tools\build_ffmpeg.py) into FFmpeg
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-h264-vmx.patch"
if errorlevel 1 (echo Applying the H.264 VMX patch failed & exit /b 1)
rem Keeps the CABAC decoder's state in registers on Xenon instead of storing and reloading it for every bin
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-cabac-xenon.patch"
if errorlevel 1 (echo Applying the CABAC patch failed & exit /b 1)
rem Copies whole-sample 16x16 macroblocks (most of a still picture) in one VMX128 call instead of three
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-h264-mc-copy.patch"
if errorlevel 1 (echo Applying the H.264 copy patch failed & exit /b 1)
rem Gives slice threads the picture's SPS id: with any id but 0, every slice after the first was refused
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-h264-slice-sps.patch"
if errorlevel 1 (echo Applying the H.264 slice SPS patch failed & exit /b 1)
rem Lets a picture have more slices than decoder threads, shared out as each thread frees up
git -C "%XBMC%" apply "%ROOT%\tools\xbmc360-h264-slice-batches.patch"
if errorlevel 1 (echo Applying the H.264 slice batches patch failed & exit /b 1)
:ffmpeg_done
echo FFmpeg 1.2 (XBMC-360 %XBMC_COMMIT:~0,8%) in %XBMC%\libraries\ffmpeg

rem libopus 1.5.2 from Xiph.org (BSD-3), checksum from downloads.xiph.org/releases/opus/SHA256SUMS.txt. Decodes the
rem stream's sound. tools\opus-1.5.2-c89.patch moves two C99 declarations; tools\build_opus.py builds it.
set "OPUS_ARCHIVE=%DEPS%\opus-1.5.2.tar.gz"
if exist "%DEPS%\opus-1.5.2\src\opus_decoder.c" goto :opus_done
if not exist "%OPUS_ARCHIVE%" curl -sSL -o "%OPUS_ARCHIVE%" https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz
powershell -NoProfile -Command "if ((Get-FileHash '%OPUS_ARCHIVE%').Hash -ne '65C1D2F78B9F2FB20082C38CBE47C951AD5839345876E46941612EE87F9A7CE1') { Write-Error 'Opus checksum mismatch'; exit 1 }"
if errorlevel 1 exit /b 1
"%SystemRoot%\System32\tar.exe" xzf "%OPUS_ARCHIVE%" -C "%DEPS%"
if errorlevel 1 exit /b 1
git -C "%ROOT%" apply -p1 --directory=deps/opus-1.5.2 tools/opus-1.5.2-c89.patch
if errorlevel 1 (echo Applying the Opus C89 patch failed & exit /b 1)
:opus_done
echo libopus 1.5.2 in %DEPS%\opus-1.5.2

rem The UI's fonts (SIL Open Font License 1.1): Outfit and Space Grotesk from Google Fonts.
rem tools\build_fonts.py bakes them into src\ui_fonts.h; they are only needed again when the text styles change.
set "FONTS=%DEPS%\fonts"
if exist "%FONTS%\Outfit-wght.ttf" if exist "%FONTS%\SpaceGrotesk-wght.ttf" goto :fonts_done
if not exist "%FONTS%" mkdir "%FONTS%"
curl -sSL -o "%FONTS%\Outfit-wght.ttf" "https://raw.githubusercontent.com/google/fonts/main/ofl/outfit/Outfit%%5Bwght%%5D.ttf"
curl -sSL -o "%FONTS%\Outfit-OFL.txt" https://raw.githubusercontent.com/google/fonts/main/ofl/outfit/OFL.txt
curl -sSL -o "%FONTS%\SpaceGrotesk-wght.ttf" "https://raw.githubusercontent.com/google/fonts/main/ofl/spacegrotesk/SpaceGrotesk%%5Bwght%%5D.ttf"
curl -sSL -o "%FONTS%\SpaceGrotesk-OFL.txt" https://raw.githubusercontent.com/google/fonts/main/ofl/spacegrotesk/OFL.txt
powershell -NoProfile -Command "if ((Get-FileHash '%FONTS%\Outfit-wght.ttf').Hash -ne 'FC7287273E66929776E2BA54F144FE699080BEC29F61BF649D70D871468AEADE' -or (Get-FileHash '%FONTS%\SpaceGrotesk-wght.ttf').Hash -ne 'ACAD6DE1FC93436F5C0F1F4137751EF04F1AEA3063E7036535970FFCFBD79F72') { Write-Error 'Font checksum mismatch'; exit 1 }"
if errorlevel 1 exit /b 1
:fonts_done
echo Outfit and Space Grotesk in %FONTS%
