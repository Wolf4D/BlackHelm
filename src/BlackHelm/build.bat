@echo off
rem Builds BlackHelm.dll (x86) with MSVC 2022 Build Tools.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist out mkdir out
cl /nologo /O2 /MT /LD /W3 /D_CRT_SECURE_NO_WARNINGS BlackHelm.cpp /Fe:out\BlackHelm.dll /Fo:out\ /link /DEF:BlackHelm.def user32.lib winmm.lib || exit /b 1
echo OK
