@echo off
rem Builds dualsense.dll (x64) with MSVC 2022. Output: ..\bin\dualsense.dll — copy it into your GameMaker
rem project's Included Files (datafiles\).
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath 2^>nul`) do set VSPATH=%%i
if "%VSPATH%"=="" set VSPATH=C:\Program Files\Microsoft Visual Studio\2022\Community
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /W3 /EHsc /LD dualsense.cpp dualsense_haptic.cpp /Fe:..\bin\dualsense.dll /link /MACHINE:X64
del *.obj ..\bin\*.exp ..\bin\*.lib 2>nul
