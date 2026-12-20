@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
python -B ..\memory\prepare.py || exit /b 1
set "T=..\..\tools"
set "R=%T%\oot3d\native_a32_runtime"
set "V=%R%\upstream\recomp"
set "G=%T%\oot3d\native_game_runtime"
cl /nologo /LD /EHsc /O2 /std:c++20 /DOPTIONB_MEMORY /DOPTIONB_FLOAT /DOPTIONB_INTEGER /I"%G%" /I"%R%" /I"%R%\upstream" /I"%T%\triaevum_release\vendor\include" ..\translate.cpp ..\memory\bus.cpp bus_runtime.cpp "%G%\oot3d_native_a32_memory_bus_defaults.cpp" "%R%\oot3d_native_a32_vfp_ops.cpp" "%V%\a32_vfp_binary64.cpp" "%V%\a32_vfp_transport.cpp" "%V%\a32_core_alu.cpp" reference.cpp /Fe:integer.dll
