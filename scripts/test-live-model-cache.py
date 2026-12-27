"""Offline tests for the live model catalog and shared store."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('live_models', Path(__file__).with_name('prepare-live-models.py'))
models = importlib.util.module_from_spec(spec)
spec.loader.exec_module(models)


class ModelCacheTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parent)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / 'runtime'
        self.store = Path(self.temp.name) / 'store'
        self.data = b'model bytes'
        self.entry = dict(path='models/test/model.bin', url='https://example.invalid/model',
                          sha256=hashlib.sha256(self.data).hexdigest(), size=len(self.data))

    def fetch(self, entry, destination):
        destination.write_bytes(self.data)

    def test_download_and_reuse(self):
        models.prepare(self.entry, self.root, self.store, self.fetch)
        local = self.root / self.entry['path']
        blob = self.store / 'sha256' / self.entry['sha256'][:2] / self.entry['sha256']
        self.assertTrue(local.samefile(blob))
        models.prepare(self.entry, self.root, self.store, lambda *_: self.fail('Unexpected download'))

    def test_import_legacy_file(self):
        legacy = self.store / 'test/model.bin'
        legacy.parent.mkdir(parents=True)
        legacy.write_bytes(self.data)
        models.prepare(self.entry, self.root, self.store, lambda *_: self.fail('Unexpected download'))
        self.assertEqual((self.root / self.entry['path']).read_bytes(), self.data)
        self.assertEqual(legacy.read_bytes(), self.data)

    def test_reject_corrupt_download_and_store(self):
        with self.assertRaises(ValueError):
            models.prepare(self.entry, self.root, self.store, lambda _, p: p.write_bytes(b'bad'))
        blob = self.store / 'sha256' / self.entry['sha256'][:2] / self.entry['sha256']
        self.assertFalse(blob.exists())
        blob.write_bytes(b'bad')
        with self.assertRaises(ValueError):
            models.prepare(self.entry, self.root, self.store, self.fetch)

    def test_preserve_mismatched_local(self):
        local = self.root / self.entry['path']
        local.parent.mkdir(parents=True)
        local.write_bytes(b'old')
        with self.assertRaises(ValueError):
            models.prepare(self.entry, self.root, self.store, self.fetch)
        models.prepare(self.entry, self.root, self.store, self.fetch, replace_mismatched=True)
        self.assertEqual(local.read_bytes(), self.data)
        self.assertEqual([p.read_bytes() for p in local.parent.glob('*.unverified-*')], [b'old'])

    def test_reject_invalid_paths(self):
        for path in ('../outside', '/outside', 'models/../outside', 'models\\outside', '.'):
            with self.subTest(path=path), self.assertRaises(ValueError):
                models.validate_entry({**self.entry, 'path': path})

    def test_catalog_consistency(self):
        catalog = json.loads(models.CATALOG.read_text(encoding='utf-8'))
        paths = {}
        for entries in catalog['groups'].values():
            for entry in entries:
                models.validate_entry(entry)
                self.assertRegex(entry['source_hash'], r'^(sha256:[0-9a-f]{64}|git-blob-sha1:[0-9a-f]{40})$')
                self.assertEqual(paths.setdefault(entry['path'], entry['sha256']), entry['sha256'])
        self.assertIn('base', catalog['groups'])

    def test_ollama_stage_keeps_manifests_independent(self):
        manifest = {**self.entry, 'path': 'models/ollama/manifests/registry.ollama.ai/library/test/1'}
        blob = {**self.entry, 'path': 'models/ollama/blobs/sha256-' + self.entry['sha256']}
        catalog = {'groups': {'test': [blob, manifest]}}
        for entry in (blob, manifest):
            path = self.root / entry['path']
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(self.data)
        destination = self.root / 'staging'
        with patch.object(models, 'RUNTIME', self.root):
            models.stage_ollama(catalog, 'test:1', destination)
        source = self.root / manifest['path']
        staged = destination / manifest['path'].removeprefix('models/ollama/')
        self.assertFalse(source.samefile(staged))
        staged.write_bytes(b'changed')
        self.assertEqual(source.read_bytes(), self.data)

    def test_runtime_manifest_is_independent_of_store(self):
        entry = {**self.entry, 'path': 'models/ollama/manifests/registry.ollama.ai/library/test/1'}
        models.prepare(entry, self.root, self.store, self.fetch)
        local = self.root / entry['path']
        blob = self.store / 'sha256' / entry['sha256'][:2] / entry['sha256']
        self.assertFalse(local.samefile(blob))
        local.write_bytes(b'changed')
        self.assertEqual(blob.read_bytes(), self.data)


if __name__ == '__main__':
    unittest.main()
