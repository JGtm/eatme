@echo off
rem Builds eatme_screen.asi. Visual Studio 2022, x64 tools.
call "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0"
cl /nologo /std:c++17 /utf-8 /O2 /EHa /W3 /MT /D_CRT_SECURE_NO_WARNINGS /LD eatme_screen.cpp minhook\src\hook.c minhook\src\buffer.c minhook\src\trampoline.c minhook\src\hde\hde64.c d2d1.lib dwrite.lib windowscodecs.lib ole32.lib user32.lib kernel32.lib /Fe:eatme_screen.asi
