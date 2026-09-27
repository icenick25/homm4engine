@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64
if errorlevel 1 exit /b %errorlevel%
rem Codex can provide an uppercase PATH while VsDevCmd adds title-case Path.
rem Re-create a single canonical entry so MSBuild's .NET process launcher does not
rem reject the environment as a duplicate-key dictionary.
set "E4H_PATH=%PATH%"
set PATH=
set "Path=%E4H_PATH%"
set E4H_PATH=
cd /d "%~dp0..\upstream\engine4heroes-master"
MSBuild.exe engine4heroes-vs2019.vcxproj /m /property:Platform=x64 /property:Configuration=Debug-SDL3 /property:PlatformToolset=v143 /verbosity:minimal
exit /b %errorlevel%
