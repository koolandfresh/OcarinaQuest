"""Stage only the scene recipes and checked project inputs for internal parity testing."""
from hashlib import sha256
import json
from pathlib import Path, PurePosixPath
from zipfile import ZipFile


def stage_scenes(src, archive, assets, args):
    manifest = json.loads((src/'tools/ocarinaquest_installer/QuestVrData.json').read_text())
    entries = []
    bindings = {}
    with ZipFile(archive) as z:
        if len(set(z.namelist())) != len(z.namelist()):
            raise ValueError("Duplicate entries in scene archive")
        for name, digest in manifest.items():
            path = PurePosixPath(name)
            if name.startswith('shader-seeds/'):
                if path.suffix == '.json':
                    data = z.read(name)
                    if sha256(data).hexdigest() != digest:
                        raise ValueError(f"Unexpected shader list {name}")
                    dest = assets/'setup/data/shaders'/path.name
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    dest.write_bytes(data)
                continue
            if ('..' in path.parts or '\\' in name or str(path) != name or
                    not name.startswith(('mods/topscreen/', 'vr_backdrops/', 'vr_town/'))):
                raise ValueError(f"Unexpected scene path {name}")
            recipe = name.endswith('.twn')
            source = name + ('.recipe' if recipe else '')
            data = z.read(source)
            if not recipe and sha256(data).hexdigest() != digest:
                raise ValueError(f"Unexpected scene input {source}")
            target = assets/'vr'/source
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            entries.append(f'{digest} {name}')
            if path.name in ('atlas_overrides.o3tu', 'zelda_link_ext.zar'):
                bindings[path.name] = 'data/' + name
    args[args.index('--topscreen-texture-overrides') + 1] = bindings['atlas_overrides.o3tu']
    args.extend(['--topscreen-link-animations', bindings['zelda_link_ext.zar']])
    (assets/'vr-scenes.txt').write_text('\n'.join([str(len(entries)), *entries]) + '\n')
