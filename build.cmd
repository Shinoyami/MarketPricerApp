@echo off
rem Builds the program into %1 (a folder): build.cmd <out> <folder for intermediate files, with pack.py's output in it>
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if not exist "%~2" mkdir "%~2"
if not exist "%~1" mkdir "%~1"
rc /nologo /i "%~2" /fo "%~2\app.res" app.rc || exit /b 1
cl /nologo /MP /O2 /MT /std:c++20 /EHsc /utf-8 /W4 /wd4100 /wd4458 /external:I ..\POEFixer /external:W0 /I ..\POEFixer /I ..\POEFixer\imgui /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /Fo"%~2\\" /Fe"%~1\MarketPricer.exe" main.cpp imgui_impl_win32.cpp imgui_impl_dx11.cpp ..\POEFixer\imgui\imgui.cpp ..\POEFixer\imgui\imgui_draw.cpp ..\POEFixer\imgui\imgui_tables.cpp ..\POEFixer\imgui\imgui_widgets.cpp "%~2\app.res" /link /SUBSYSTEM:WINDOWS
