"""Prepare verified live models from the shared SHA-256 store."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import uuid

SCRIPTS = Path(__file__).resolve().parent
RUNTIME = SCRIPTS.parent / '.tools' / 'live-backends'
CATALOG = SCRIPTS / 'live-model-manifest.json'


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as source:
        while block := source.read(1024 * 1024):
            result.update(block)
    return result.hexdigest()


def validate_entry(entry):
    name = entry['path']
    path = PurePosixPath(name)
    if (not name or not path.parts or path.is_absolute() or '..' in path.parts or
            '\\' in name or ':' in name or str(path) != name):
        raise ValueError('Invalid catalog path')
    if not re.fullmatch(r'[0-9a-f]{64}', entry['sha256']):
        raise ValueError('Invalid catalog hash')
    if 'content_base64' not in entry and not entry.get('url', '').startswith('https://'):
        raise ValueError('Invalid catalog source')
    return path


def matches(path, entry):
    return (path.is_file() and
            ('size' not in entry or path.stat().st_size == entry['size']) and
            digest(path) == entry['sha256'])


def target_path(root, entry):
    path = root.joinpath(*validate_entry(entry).parts)
    # A linked file is permitted. Linked directories may escape the runtime.
    if not path.parent.resolve().is_relative_to(root.resolve()):
        raise ValueError('Catalog directory escapes runtime')
    return path


def fetch(entry, destination):
    if 'content_base64' in entry:
        destination.write_bytes(base64.b64decode(entry['content_base64'], validate=True))
    elif entry.get('size', 0) >= 32 * 1024 * 1024:
        subprocess.run([sys.executable, str(SCRIPTS / 'download-ranged.py'),
                        entry['url'], str(destination), entry['sha256'],
                        '--size', str(entry['size'])], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        with urllib.request.urlopen(entry['url'], timeout=90) as source, destination.open('wb') as output:
            shutil.copyfileobj(source, output, 1024 * 1024)


def link_or_copy_to_store(source, destination):
    try:
        os.link(source, destination)
    except OSError:
        shutil.copyfile(source, destination)


def link_runtime(source, destination, mutable=False):
    if mutable:
        shutil.copyfile(source, destination)
        return
    try:
        os.link(source, destination)
    except OSError:
        destination.symlink_to(source.resolve())


def prepare(entry, root, store, fetcher=fetch, replace_mismatched=False):
    local = target_path(root, entry)
    blob = store / 'sha256' / entry['sha256'][:2] / entry['sha256']
    local_valid = matches(local, entry)
    if local.exists() and not local_valid and not replace_mismatched:
        raise ValueError('Existing runtime file differs from catalog')
    same_file = local_valid and blob.exists() and local.samefile(blob)
    if blob.exists() and not same_file and not matches(blob, entry):
        raise ValueError('Shared model differs from catalog')
    if not blob.exists():
        blob.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=blob.parent) as temporary:
            staged = Path(temporary) / 'model'
            legacy = store.joinpath(*validate_entry(entry).parts[1:]) if entry['path'].startswith('models/') else None
            legacy_valid = legacy is not None and legacy.exists() and matches(legacy, entry)
            source = legacy if legacy_valid else local if local_valid else None
            if source is not None:
                link_or_copy_to_store(source, staged)
            else:
                if legacy is not None and legacy.exists() and not replace_mismatched:
                    raise ValueError('Existing model differs from catalog')
                fetcher(entry, staged)
            if not (local_valid and staged.samefile(local)) and not matches(staged, entry):
                raise ValueError('Downloaded model differs from catalog')
            try:
                os.link(staged, blob)
            except FileExistsError:
                if not matches(blob, entry):
                    raise ValueError('Concurrent shared model differs from catalog') from None
    mutable = entry['path'].startswith('models/ollama/manifests/')
    if not mutable and (same_file or (local.exists() and local.samefile(blob))):
        return
    local.parent.mkdir(parents=True, exist_ok=True)
    # Stage the link beside its destination so replacement is atomic.
    with tempfile.TemporaryDirectory(dir=local.parent) as temporary:
        link = Path(temporary) / 'model'
        link_runtime(blob, link, mutable=mutable)
        backup = None
        if local.exists() and not local_valid:
            backup = local.with_name(local.name + '.unverified-' + uuid.uuid4().hex)
            os.replace(local, backup)
        try:
            os.replace(link, local)
        except OSError:
            if backup is not None:
                os.replace(backup, local)
            raise


def ollama_entries(catalog, model):
    if not re.fullmatch(r'[a-zA-Z0-9._-]+:[a-zA-Z0-9._-]+', model):
        raise ValueError('Expected an Ollama model:tag')
    name, tag = model.split(':')
    manifest = f'models/ollama/manifests/registry.ollama.ai/library/{name}/{tag}'
    groups = [entries for entries in catalog['groups'].values()
              if any(entry['path'] == manifest for entry in entries)]
    if len(groups) != 1:
        raise ValueError('Ollama model is not in the pinned catalog')
    return groups[0]


def stage_ollama(catalog, model, destination):
    if not destination.resolve().is_relative_to(RUNTIME.resolve()):
        raise ValueError('Ollama staging directory must be inside the runtime')
    entries = ollama_entries(catalog, model)
    for entry in entries:
        if not matches(target_path(RUNTIME, entry), entry):
            raise ValueError('Required Ollama model differs from catalog or is missing')
    for entry in entries:
        source = target_path(RUNTIME, entry)
        relative = entry['path'].removeprefix('models/ollama/')
        target = target_path(destination, {**entry, 'path': relative})
        target.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=target.parent) as temporary:
            staged = Path(temporary) / 'model'
            if relative.startswith('manifests/'):
                # Ollama may change tags. Keep its mutable manifests independent.
                shutil.copyfile(source, staged)
            else:
                if target.exists() and target.samefile(source):
                    continue
                if target.exists() and not matches(target, entry):
                    raise ValueError('Staged Ollama blob differs from catalog')
                try:
                    os.link(source, staged)
                except OSError:
                    staged.symlink_to(source.resolve())
            os.replace(staged, target)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--group', action='append', default=[])
    parser.add_argument('--path', action='append', default=[])
    parser.add_argument('--ollama-model', action='append', default=[])
    parser.add_argument('--verify-group', action='append', default=[])
    parser.add_argument('--verify-path', action='append', default=[])
    parser.add_argument('--verify-ollama', action='append', default=[])
    parser.add_argument('--stage-ollama')
    parser.add_argument('--stage-directory', type=Path)
    parser.add_argument('--models-directory', default=os.environ.get('MODELS_DIRECTORY'))
    parser.add_argument('--config-only', action='store_true')
    parser.add_argument('--replace-mismatched', action='store_true')
    parser.add_argument('--import-existing', action='store_true')
    parser.add_argument('--verify-local', action='store_true')
    args = parser.parse_args()
    catalog = json.loads(CATALOG.read_text(encoding='utf-8'))
    if catalog['version'] != 1 or any(group not in catalog['groups'] for group in args.group + args.verify_group):
        parser.error('Unknown catalog version or group')
    selected = []
    all_entries = [entry for entries in catalog['groups'].values() for entry in entries]
    for model in args.ollama_model:
        selected.extend(ollama_entries(catalog, model))
    for name in args.path:
        found = [entry for entry in all_entries
                 if entry['path'] == name or entry['path'].startswith(name + '/')]
        if not found:
            parser.error('Path is not in the pinned catalog')
        selected.extend(found)
    if args.stage_ollama:
        if not args.stage_directory:
            parser.error('--stage-directory is required')
        stage_ollama(catalog, args.stage_ollama, args.stage_directory)
    if not args.group and not selected and not args.verify_local and not args.verify_group and not args.verify_path and not args.verify_ollama and not args.stage_ollama and not args.import_existing:
        parser.error('Specify a group or --verify-local')
    if args.import_existing:
        if not args.models_directory:
            parser.error('MODELS_DIRECTORY is required')
        store = Path(args.models_directory).resolve()
        imported = skipped = 0
        seen = set()
        def no_download(*_):
            raise ValueError('Existing model is unavailable')
        for entry in all_entries:
            if entry['path'] in seen:
                continue
            seen.add(entry['path'])
            if not target_path(RUNTIME, entry).is_file():
                continue
            try:
                prepare(entry, RUNTIME, store, no_download)
                imported += 1
            except ValueError:
                skipped += 1
                print(f'Skipped catalog entry: {entry["path"]}', flush=True)
            if (imported + skipped) % 25 == 0:
                print(f'Imported {imported}; skipped {skipped}.', flush=True)
        print(f'Import complete. Verified {imported}; skipped {skipped}.')
    for name in args.verify_path:
        entries = [entry for entry in all_entries
                   if entry['path'] == name or entry['path'].startswith(name + '/')]
        if not entries or any(not matches(target_path(RUNTIME, entry), entry) for entry in entries):
            raise ValueError('Required model path differs from catalog or is missing')
    for model in args.verify_ollama:
        for entry in ollama_entries(catalog, model):
            if not matches(target_path(RUNTIME, entry), entry):
                raise ValueError('Required Ollama model differs from catalog or is missing')
    for group in args.verify_group:
        for entry in catalog['groups'][group]:
            if not matches(target_path(RUNTIME, entry), entry):
                raise ValueError('Required runtime model differs from catalog or is missing')
    if args.verify_local:
        seen = set()
        for entries in catalog['groups'].values():
            for entry in entries:
                local = target_path(RUNTIME, entry)
                if entry['path'] not in seen and local.exists() and not matches(local, entry):
                    raise ValueError('Existing runtime file differs from catalog')
                seen.add(entry['path'])
    if (args.group or selected) and not args.models_directory:
        parser.error('MODELS_DIRECTORY is required')
    if args.group or selected:
        store = Path(args.models_directory).resolve()
        selected.extend(entry for group in args.group for entry in catalog['groups'][group])
        seen = set()
        for entry in selected:
            if entry['path'] in seen or (args.config_only and entry['path'].endswith('.safetensors')):
                continue
            prepare(entry, RUNTIME, store, replace_mismatched=args.replace_mismatched)
            seen.add(entry['path'])
    print('Live model verification complete.')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.SubprocessError):
        print('Live model preparation failed. Check the catalog, shared store and file access.', file=sys.stderr)
        sys.exit(1)
