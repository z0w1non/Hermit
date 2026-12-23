"""Fetch the approved SAM 3D Body artifacts from a verified public mirror."""
import hashlib
import json
import pathlib
import subprocess
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
DEST = ROOT / '.tools/live-backends/models/sam3d-body'
MIRROR = 'jetjodh/sam-3d-body-dinov3'
REVISION = '1f026b2cc9076fd460243dae553cff9b0dcd199d'
FILES = {
    'LICENSE': ('git', 'e58d758cc3d92e6d1a57b52f7e4d203d02a67e98', 8204),
    'model_config.yaml': ('git', 'c43c46e52f41c76094a6fdfe12aee0348213a82b', 1488),
    'model.ckpt': ('sha256', 'b5a2f9d305dd02626b967aa2e86021fba07065df66ce7a7e00ffb9664f150abf', 2109129346),
    'assets/mhr_model.pt': ('sha256', '352e271a6c42729c68554ceaea0c955e866970160c31e35506d782dc0f7377bc', 696110248),
}


def verified(path, kind, expected, size):
    if not path.is_file() or path.stat().st_size != size:
        return False
    digest = hashlib.sha1(f'blob {size}\0'.encode()) if kind == 'git' else hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest() == expected


def main():
    for name, (kind, digest, size) in FILES.items():
        target = DEST / name
        if verified(target, kind, digest, size):
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        url = f'https://huggingface.co/{MIRROR}/resolve/{REVISION}/{name}'
        if kind == 'sha256':
            subprocess.run([sys.executable, str(ROOT / 'scripts/download-ranged.py'), url,
                            str(target), digest, '--size', str(size)], check=True)
        else:
            with urllib.request.urlopen(url, timeout=60) as response:
                target.write_bytes(response.read())
        if not verified(target, kind, digest, size):
            raise RuntimeError('SAM artifact verification failed')
    print('SAM 3D Body artifacts verified')


if __name__ == '__main__':
    main()
