@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
python -B prepare.py || exit /b 1
set "T=..\..\tools"
cl /nologo /LD /EHsc /O2 /std:c++20 /DOPTIONB_MEMORY /I"%T%\oot3d\native_game_runtime" /I"%T%\oot3d\native_a32_runtime\upstream" /I"%T%\triaevum_release\vendor\include" ..\translate.cpp bus.cpp bus_runtime.cpp "%T%\oot3d\native_game_runtime\oot3d_native_a32_memory_bus_defaults.cpp" host.cpp /Fe:memory.dll
