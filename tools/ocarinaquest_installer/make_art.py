"""Build the installer's materials from the game's procedural VR menu code.
Run in a VS x64 developer prompt (cl), or with a C++17 compiler on PATH.
No ROM or third party UI graphics are used.
"""
import gzip
import re
import shutil
import struct
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parent
out = root / 'art'
out.mkdir(exist_ok=True)
stone = (root.parent / 'oot3d/native_game_runtime/oot3d_vr_stone.cpp').read_text(encoding='utf-8')
palette = stone[stone.index('struct Colour {'):stone.index('constexpr StoneLook kTwinrovaIce')]
palette = re.sub(r'static_cast<size_t>\(VrStone::Count\)', str(palette.count('{{') - 1), palette)
noise = stone[stone.index('struct Noise {'):stone.index('// ETC1 (and ETC1A4')]
source = """#include <vector>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
""" + palette + noise + """
int main() {
    auto fp = std::fopen("stone.bgra", "wb");
    if (!fp) return 1;
    for (int choice : {0,1,2,3,5,int(kLooks.size()-1),-1}) {
        int i = choice < 0 ? 0 : choice;
        auto bytes = choice >= 0 && i < 4 ? MakeStone(kLooks[i],512,160,26,18,34,5)
                           : MakeStone(kLooks[i],512,512,28,14,26,4);
        for(size_t n=0;n<bytes.size();n+=4) std::swap(bytes[n],bytes[n+2]);
        if (std::fwrite(bytes.data(),1,bytes.size(),fp) != bytes.size()) return 2;
    }
    return std::fclose(fp);
}
"""
(out / 'stone.cpp').write_text(source, encoding='utf-8')
if shutil.which('cl'):
    command = ['cl','/nologo','/std:c++17','/utf-8','/EHsc','/O2','stone.cpp','/Fe:stone.exe']
else:
    command = ['c++','-std=c++17','-O2','stone.cpp','-o','stone.exe']
subprocess.run(command, cwd=out, check=True)
subprocess.run([str(out / 'stone.exe')], cwd=out, check=True)
(out / 'stone.gz').write_bytes(gzip.compress((out/'stone.bgra').read_bytes(),mtime=0))
icons = root.parents[1] / 'ports/android/app/src/main/res'
png = (icons / 'mipmap-xxxhdpi/ic_launcher.png').read_bytes()
w,h = struct.unpack('>II',png[16:24])
(out / 'installer.ico').write_bytes(struct.pack('<HHHBBBBHHII',0,1,1,w,h,0,0,1,32,len(png),22)+png)
