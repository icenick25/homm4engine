@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64
if errorlevel 1 exit /b %errorlevel%
set "E4H_PATH=%PATH%"
set PATH=
set "Path=%E4H_PATH%"
set E4H_PATH=
cd /d "%~dp0..\upstream\engine4heroes-master"
MSBuild.exe src\tools\h4d-unpack-vs2019.vcxproj /property:Platform=x64 /property:Configuration=Release-SDL3 /property:PlatformToolset=v143 /verbosity:minimal
exit /b %errorlevel%
