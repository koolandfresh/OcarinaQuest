"""Stage a private Android project from the existing port. Never modify the original."""
from pathlib import Path
import os,sys,shutil,json,re,tempfile
lab=Path(__file__).resolve().parent
variant = sys.argv[1] if len(sys.argv) == 2 else 'preview'
if variant not in ('preview','device','seeded') or len(sys.argv) > 2:
    raise SystemExit('Expected preview, device or seeded')
release = variant != 'preview'
seeded = variant != 'device'
version = {'device': 109, 'seeded': 145, 'preview': 110}[variant]
src=lab.parents[1]
root=src.parent
build=Path.cwd()
assert build==Path('/root/oq-standalone-lab')
# Never overlay an old Android source set. In particular, a device-only
# build must never pick up the previous invocation's captured data.
tree=Path(tempfile.mkdtemp(dir=build, prefix='project-')) if release else build/'project'
port=tree/'ports/android'
app=port/'app'
shutil.copytree(src/'ports/android',port,dirs_exist_ok=True,ignore=shutil.ignore_patterns('build','.gradle','.git','local.properties','.idea'))
def copy(a,b):
    b.parent.mkdir(exist_ok=True,parents=True)
    shutil.copyfile(a,b)
def change(f,old,new):
    text=f.read_text()
    assert old in text,old
    f.write_text(text.replace(old,new))
for name in ['titles/oot3d/android.json','titles/mm3d/android.json','tools/oot3d/native_game_runtime/oot3d_ocarinaquest_version.h']:
    copy(src/name,tree/name)
gradle=app/'build.gradle.kts'
package='org.ocarinaquest.release' if release else 'org.ocarinaquest.standalone'
change(gradle,'applicationId = "org.ocarinaquest.vr"',f'applicationId = "{package}"')
# Standalone uses the native seed decoder and OpenXR loader instead of Forge.
change(gradle, '"triaevum_forge", "c++_shared"', '"oqseed", "openxr_loader", "c++_shared"')
if release:
    # This staged project uses the Quest sources with the public identity.
    # The base project's developer identity must still have no release variant.
    change(gradle,'    beforeVariants(selector().withFlavor("title" to "dev").withBuildType("release")) { it.enable = false }','')
if seeded:
    # The game's own library is packed with the shaders instead (Standalone.installLibrary).
    change(gradle,'"SDL2", "TriAevum", ','"SDL2", ')
change(gradle,'versionCode = 1\n',f'versionCode = {version}\n')
# The release carries the game's own version (oot3d_ocarinaquest_version.h); other builds keep a name that tells them apart.
game_version = re.search(r'#define OCARINAQUEST_VERSION "([^"]+)"', (src/'tools/oot3d/native_game_runtime/oot3d_ocarinaquest_version.h').read_text()).group(1)
name = game_version if variant == 'seeded' else ('1.0-rc-'+variant if release else '1.0-standalone-preview')
change(gradle,'versionName = ocarinaQuestVersion',f'versionName = "{name}"')
change(gradle,'    compileSdk = 35','    compileSdk = 35\n    androidResources { noCompress += listOf("seed", "kit") }')
dev=app/'src/dev'
manifest=dev/'AndroidManifest.xml'
if not release:
    change(manifest,'android:label="OcarinaQuest"','android:label="OcarinaQuest Standalone"')
change(manifest,'android:name=".TriAevumVrActivity" android:exported="true"','android:name=".TriAevumVrActivity" android:exported="false" android:process=":vr"')
change(manifest,'                <category android:name="android.intent.category.LAUNCHER" />','')
change(manifest,'    </application>','''        <activity android:name=".SetupActivity" android:exported="true"
            android:theme="@android:style/Theme.Material.NoActionBar.Fullscreen"
            android:screenOrientation="landscape"
            android:configChanges="screenSize|screenLayout|orientation|keyboardHidden|density|smallestScreenSize|uiMode">
            <intent-filter>
                <action android:name="android.intent.action.MAIN"/>
                <category android:name="android.intent.category.LAUNCHER"/>
            </intent-filter>
        </activity>
        <service android:name=".TitleBuildService" android:exported="false" android:foregroundServiceType="dataSync"/>
    </application>''')
main=app/'src/main/AndroidManifest.xml'
# The release updates itself from the project's GitHub releases (Updater.java) and keeps compiling the game while the
# headset's screen is off (TitleBuildService.java). It keeps the permissions those two need and no others.
building = ['android.permission.'+n for n in ('WAKE_LOCK', 'FOREGROUND_SERVICE', 'FOREGROUND_SERVICE_DATA_SYNC')]
kept = ['android.permission.INTERNET', 'android.permission.REQUEST_INSTALL_PACKAGES'] + building if seeded else building
main.write_text(re.sub(r'\s*<uses-permission android:name="([^"]+)"[^>]*/>',
                       lambda m: m.group(0) if m.group(1) in kept else '',
                       main.read_text()).replace('android:exported="true"','android:exported="false"'))
java=dev/'java/org/triaevum/android'
vr=java/'TriAevumVrActivity.java'
change(vr,'    @Override protected String launchProfileName()', '''    @Override public void loadLibraries() {
        super.loadLibraries();
        System.load(getMainSharedObject());
        Standalone.initialize(this);
    }
    @Override protected String getMainSharedObject() { return Standalone.library(this).getAbsolutePath(); }
    @Override protected String launchProfileName()''')
change(vr,'"triaevum_title_bootstrap", "TriAevum" }','"triaevum_title_bootstrap" }')
activity=app/'src/main/java/org/triaevum/android/TriAevumActivity.java'
if not seeded:
    change(activity,'Updater.start(this);','// Only the release updates itself.')
change(activity,'applyDeveloperEnvironment();','// No developer environment input in standalone.')
change(activity,'new File(getApplicationInfo().nativeLibraryDir, titleLibrary(root)).getAbsolutePath()','Standalone.titleLibrary(this)')
change(activity,'org.triaevum.android.forge.InstallerActivity.class','SetupActivity.class')
for name in ('Cartridge','Headset','Packed','Standalone','SetupActivity','TitleBuild','TitleBuildService','VrScenes'):copy(lab/(name+'.java'),java/(name+'.java'))
assets=dev/'assets'
copy(lab/'art.private/stone.gz',assets/'stone.gz')
for weight in ['Bold','Regular']:
    copy(src/('tools/oot3d/ui_menu/font/FiraSansCondensed-'+weight+'.ttf'),assets/(weight+'.ttf'))
copy(src/'LICENSES/FiraSans-OFL.txt',assets/'FiraSans-OFL.txt')
copy(src/'LICENSE',assets/'LICENSE.txt')
for name in ('NOTICE','THIRD_PARTY_NOTICES.md','LICENSE_SCOPE.md','SOURCE_OFFER.md'):
    copy(src/name, assets/name)
for notice in (src/'LICENSES').rglob('*'):
    if notice.is_file():
        copy(notice,assets/notice.relative_to(src))
# Keep the renderer cache from the first seeded release across app updates.
cache_dir = 'quest-110' if seeded else 'quest-local'
change(java/'Standalone.java','@CACHE_DIR@',cache_dir)
change(java/'Standalone.java','@CAPTURE_ENABLED@',str(not release).lower())
copy(build/'Zstandard-LICENSE.txt',assets/'Zstandard-LICENSE.txt')
if seeded:
    digest,length=(build/'portable.info').read_text().split()
    cache_hash,cache_length,cache_count=(build/'cache.info').read_text().split()
    change(java/'Standalone.java','@SEED_SHA256@',digest)
    change(java/'Standalone.java','@SEED_LENGTH@',length)
    change(java/'Standalone.java','@CACHE_LENGTH@',cache_length)
    change(java/'Standalone.java','@CACHE_COUNT@',cache_count)
    change(java/'Standalone.java','@CACHE_SHA256@',cache_hash)
    library_hash=(build/'library.info').read_text().split()[0]
    change(java/'Standalone.java','@LIBRARY_SHA256@',library_hash)
    copy(build/f'packed-{digest}.oqp',assets/'renderer.seed')
    copy(build/f'packed-{cache_hash}.oqp',assets/'quest.seed')
    copy(build/f'packed-{library_hash}.oqp',assets/'library.seed')
    if not os.environ.get('OQ_VR_PACK'):
        copy(lab/'quest-cache.private/pipelines-learned.json',assets/'setup/data/shaders/pipelines-quest.json')
        for file in (root/'OcarinaQuest-inputs/forge/shader-corpus').glob('pipelines-*.json'):
            copy(file,assets/'setup/data/shaders'/file.name)
else:
    for token in ('SEED_SHA256','SEED_LENGTH','CACHE_LENGTH','CACHE_COUNT','CACHE_SHA256','LIBRARY_SHA256'):
        change(java/'Standalone.java','@'+token+'@','0')
data=root/'OcarinaQuest-inputs/data'
metadata=Path(os.environ['OQ_METADATA']) if os.environ.get('OQ_METADATA') else None
if release and metadata is None:
    raise SystemExit('Set OQ_METADATA to the directory produced by prepare_metadata.py')
setup=assets/'setup'
# Only supporting project resources, settings and metadata. No user assets, title library or game files.
resources=src/'runtime/triaevum_resources'
for f in (resources/'environments').rglob('*.environment.json'):
    copy(f,setup/'resources'/f.relative_to(resources))
copy(resources/'gamecontrollerdb.txt',setup/'resources/gamecontrollerdb.txt')
for n in ['scene_lights.json','water_textures.txt']:
    copy(metadata/n if metadata else next((data/'cache').rglob(n)),setup/'resources'/n)
defaults=json.loads((src/'config/topscreen_ui.example.json').read_text())
defaults.update(hud_scale=0.699999988079071,touch_layout=False)
config=setup/'data/config/topscreen_ui.json'
config.parent.mkdir(parents=True,exist_ok=True)
config.write_text(json.dumps(defaults,indent=2,sort_keys=True)+'\n')
(setup/'resources/empty.o3tu').write_bytes(b'O3TU'+bytes([2])+bytes(11))
process_file=metadata/'process-manifest.json' if metadata else next((data/'titles').rglob('process-manifest.json'))
manifest=json.loads(process_file.read_text())
for field,name in [('code_bin_path','code.bin'),('exheader_path','exheader.bin'),('romfs_image_path','romfs.bin')]:
    manifest['source'][field]=name
(assets/'process.json').write_text(json.dumps(manifest))
# The compiler that turns the player's own copy into the game's code on the headset (../title/README.md)
title_kit=os.environ.get('OQ_TITLE_KIT')
if seeded and not title_kit:
    raise SystemExit('A seeded build needs OQ_TITLE_KIT, the folder written by quest-standalone/title/make_kit.py')
change(java/'TitleBuild.java','@TITLE_ID@',(Path(title_kit)/'title.id').read_text().strip() if title_kit else '')
if title_kit:
    copy(Path(title_kit)/'title.kit',assets/'title.kit')
    for notice in (Path(title_kit)/'licenses').rglob('*'):
        if notice.is_file():copy(notice,assets/'LICENSES'/notice.name)
args=['--a32-process-manifest','game/process-manifest.json','--resource-root','resources','--renderer','nri',
    '--ui-profile','topscreen','--config','data/config/TriAevum.android.json','--save-data','data/savedata',
    '--renderer-cache-directory','data/cache/'+cache_dir,'--output','data/runtime-state.json',
    '--pica-aot-shader-pack','data/shaders/portable.o3ps',
    '--gameplay-timing','native30_interpolated','--presentation-rate','60','--input-admission','auto',
    '--initialize-config','product','--width','640','--height','360','--topscreen-config','data/config/topscreen_ui.json',
    '--topscreen-texture-overrides','resources/empty.o3tu','--water-texture-catalog','resources/water_textures.txt',
    '--scene-light-catalog','resources/scene_lights.json']
scene_pack = os.environ.get('OQ_VR_PACK')
if variant == 'seeded' and not scene_pack:
    raise SystemExit('A full seeded candidate needs OQ_VR_PACK from the scene packer (pack_private_pc.py --quest)')
change(java/'Standalone.java', '@VR_SCENES@', str(bool(scene_pack)).lower())
if scene_pack:
    from stage_scenes import stage_scenes
    stage_scenes(src, Path(scene_pack), assets, args)
if not seeded:
    pos=args.index('--pica-aot-shader-pack')
    del args[pos:pos+2]
scopes={}
for i in range(1,len(args),2):
    if '/' in args[i] or args[i]=='resources':
        scopes[args[i-1]]='relative'
        args[i]='${profile_dir}/'+args[i]
args.append('--vr')
(setup/'TriAevum.android.vr.launch.json').write_text(json.dumps(dict(format='oot3d_native_game_launch_profile_v1',arguments=args,path_scopes=scopes)))
(build/'android-project.path').write_text(str(port))
if release:
    for name in (('SDL2',) if seeded else ('SDL2','TriAevum'))+('c++_shared','openxr_loader','triaevum_title_bootstrap','triaevum_title_aot','oqseed'):
        filename=f'lib{name}.so'
        copy(build/'libs/arm64-v8a'/filename, tree/'libs/arm64-v8a'/filename)
print('Standalone project staged',package,variant,version)
