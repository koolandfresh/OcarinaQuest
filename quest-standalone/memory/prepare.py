"""Build a lab-only translation unit. The bundled JSON headers only support declarations."""
from pathlib import Path
runtime=Path(__file__).resolve().parents[2]/'tools/oot3d/native_game_runtime'
src=(runtime/'oot3d_native_a32_memory.cpp').read_text(encoding='utf8')
start=src.index('nlohmann::json NativeA32Memory::CaptureState()')
end=src.index('void NativeA32Memory::SetRangeWatch(',start)
assert src[start:end].count('NativeA32Memory::')==2
src=src[:start]+src[end:]
Path('bus_runtime.cpp').write_text(src.replace('#include <nlohmann/json.hpp>',''),encoding='utf8')
