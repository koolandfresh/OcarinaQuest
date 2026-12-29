"""Recompile staged translation units and link privately. Original build is read-only."""
from pathlib import Path
import os, shlex, shutil, subprocess

lab = Path(__file__).resolve().parent
build = Path('/root/triaevum-android-build/runtime')
src = lab.parents[1]
work = Path('/root/oq-standalone-lab')
out = work / 'capture'
out.mkdir(exist_ok=True)
lib = work / 'libs/arm64-v8a/libTriAevum.so'
ndk = Path('/root/triaevum-android-tools/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/bin')
os.chdir(build)
commands = subprocess.check_output(['ninja','-t','commands','product/libTriAevum.so'],text=True).splitlines()

def args(command):
    return shlex.split(command.replace('/root/oot3d/src/',str(src)+'/')
                       .replace('/root/triaevum-android-build/runtime/',str(build)+'/'))

def compile_unit(name, prefix, edits):
    line, = (x for x in commands if x.endswith('/'+name))
    cc = args(line)
    original = Path(cc[-1])
    assert cc[-2]=='-c' and original.is_relative_to(src)
    source = original.read_text()
    for at, change in edits:
        assert source.count(at)==1, (name,at)
        source=source.replace(at,change)
    (out/name).write_text(prefix+'\n'+source)
    cc[-1]=str(out/name)
    cc[cc.index('-o')+1]=str(out/(name+'.o'))
    cc[cc.index('-MF')+1]=str(out/(name+'.d'))
    assert cc[0]==str(ndk/'clang++')
    subprocess.run(cc+['-I'+str(original.parent),'-I'+str(lab),'-I'+str(out)],check=True)
    return out/(name+'.o')

call = '        mPicaEffectiveShaderInventory.Observe(\n            Extension::PicaAotShaderStage::Vertex,'
draw = compile_unit('gfx_vulkan_pica_draw.cpp',
    '#include "capture.h"\nvoid OQCaptureLocation(int s,int r){StandaloneCapture::scene(s,r);}',
    [(call,'        ::StandaloneCapture::observe(effectiveDraw.FragmentShaderSource);\n'+call)])
view = '  const uint32_t view = snapshot.PlayStateAddress + kPlayViewOffset;'
scene = compile_unit('oot3d_native_a32_scene_view.cpp',
    'void OQCaptureLocation(int,int);',[(view,
    """  uint8_t captureRoom=0xff;
  if(!snapshot.FileSelect) (void)memory.Read8(snapshot.PlayStateAddress+0x4C30U,&captureRoom);
  ::OQCaptureLocation(snapshot.SceneId ? static_cast<int>(*snapshot.SceneId) : -1,
                      static_cast<int8_t>(captureRoom));
""" + view)])
base=(src/'runtime/three_ds_recomp/src/fast/backends/gfx_vulkan_pica.cpp').read_text()
bindings=base[base.index('    std::array<VkDescriptorSetLayoutBinding, 14 +'):base.index('    VkDescriptorSetLayoutCreateInfo descriptorInfo')]
push=base[base.index('    VkPushConstantRange nativeDrawPush'):base.index('    pipelineInfo.pushConstantRangeCount')]
assert 'bindings.back()' in bindings and 'nativeDrawPush.size' in push
(out/'standalone_base_layout.inc').write_text(bindings+push)
pipelines = compile_unit('gfx_vulkan_pica_pipelines.cpp','',[
    ('namespace Fast {','namespace Fast {\n#include "lighting_layout.h"'),
    ('    const auto makeEyeForm = [&]', '    StandaloneLightingLayout lighting{mDevice};\n    const auto makeEyeForm = [&]'),
    ('            parts.Vertex = module(item.Descriptor.VertexSpirv);',
     '''            const bool pointShadow = Extension::HasPicaShaderInstrumentationFeature(
                entry.AppliedFeatures, Extension::PicaShaderInstrumentationFeature::PointShadowLighting);
            const auto layout = pointShadow ? lighting.get() : mNativePicaPipelineLayout;
            parts.Vertex = module(item.Descriptor.VertexSpirv);'''),
    ('            parts.Layout = mNativePicaPipelineLayout;', '            parts.Layout = layout;'),
    ('            if (!supported) {\n                ++leftOut;',
     '''            if (!supported) {
                SPDLOG_WARN("Standalone eye skip {:016x}: {}", source.Id,
                            fragment.empty() ? "missing fragment" : "unsupported attributes");
                ++leftOut;'''),
    ('''            else ++leftOut;
        } catch (const std::exception&) {
            ++leftOut;''',
     '''            else {
                SPDLOG_WARN("Standalone eye skip {:016x}: Vulkan result {}", source.Id, int(result));
                ++leftOut;
            }
        } catch (const std::exception& error) {
            SPDLOG_WARN("Standalone eye skip {:016x}: {}", entry.FragmentSource.Id, error.what());
            ++leftOut;''')
])
link = args(commands[-1].split(' && ')[1])
assert link[0]==str(ndk/'clang++')
for archive,units in [(Path('three_ds_recomp_runtime/src/three_ds_recomp_runtime.a'),[draw,pipelines]),
                      (Path('product/liboot3d_native_game_runtime.a'),[scene])]:
    copy=out/archive.name
    shutil.copyfile(archive,copy)
    subprocess.run([ndk/'llvm-ar','rs',copy,*units],check=True)
    link[link.index(str(archive))]=str(copy)
link[link.index('-o')+1]=str(out/lib.name)
dep, = [i for i,x in enumerate(link) if x.startswith('--dependency-file=')]
link[dep]='--dependency-file='+str(out/'link.d')
subprocess.run(link,check=True)
subprocess.run([ndk/'llvm-strip','--strip-all',out/lib.name,'-o',out/'stripped.so'],check=True)
assert b'OQ_SHADER_CAPTURE' in (out/'stripped.so').read_bytes()
(out/'stripped.so').replace(lib)
print('Staged capture renderer',lib.stat().st_size)
