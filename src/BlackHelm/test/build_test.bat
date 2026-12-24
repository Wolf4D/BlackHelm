@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /EHsc /D_CRT_SECURE_NO_WARNINGS occl_test.cpp user32.lib winmm.lib >nul || exit /b 1
