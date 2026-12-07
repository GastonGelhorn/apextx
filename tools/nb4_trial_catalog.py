# SPDX-License-Identifier: GPL-2.0-only
"""Firmware packages embedded only in the internal Flasher."""
import hashlib
import json
from pathlib import Path
import re
import tempfile

from nb4_releases import Version
from nb4_update_image import TARGETS

MAX_PACKAGE = 128 * 1024 * 1024


def build_catalog(source, destination):
    """Verify both firmware artifacts against their CI checksums and manifests."""
    from nb4_integrated_update import Package, unpack_package

    destination.mkdir(parents=True, exist_ok=True)
    entries = {}
    for model, target in TARGETS.items():
        artifact = source / model
        revision = (artifact / 'COMMIT').read_text(encoding='ascii').strip()
        if not re.fullmatch(r'[0-9a-f]{40}', revision):
            raise ValueError(f'Invalid trial revision for {model}.')
        (archive,) = artifact.glob('*-trial.zip')
        if not 0 < archive.stat().st_size <= MAX_PACKAGE:
            raise ValueError(f'Invalid trial archive size for {model}.')
        data = archive.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        sums = (line.split() for line in (artifact / 'SHA256SUMS').read_text(encoding='ascii').splitlines())
        expected = [fields[0] for fields in sums if len(fields) == 2 and fields[1] == './' + archive.name]
        if expected != [digest]:
            raise ValueError(f'Trial archive checksum mismatch for {model}.')
        with tempfile.TemporaryDirectory(prefix='apextx-trial-catalog-') as folder:
            package = Package(unpack_package(data, Path(folder) / 'package'))
            version = Version(package.manifest['release']).text
            if package.target != target or package.manifest.get('trial') is not True:
                raise ValueError(f'The trial package does not match {model}.')
        (destination / f'{model}.zip').write_bytes(data)
        entries[model] = dict(revision=revision, version=version, sha256=digest, size=len(data))
    if len({(entry['revision'], entry['version']) for entry in entries.values()}) != 1:
        raise ValueError('The trial packages come from different builds.')
    (destination / 'catalog.json').write_text(json.dumps(entries) + '\n', encoding='ascii')


class TrialCatalog:
    def __init__(self, directory):
        self.directory = directory
        path = self.directory / 'catalog.json'
        self.entries = json.loads(path.read_text(encoding='ascii')) if path.is_file() else {}

    def offer(self, target):
        model = next((name for name, value in TARGETS.items() if value == target), 'nb4')
        item = self.entries.get(model)
        if item:
            return {key: item[key] for key in ('revision', 'version')}

    def package(self, model):
        item = self.entries.get(model)
        if model not in TARGETS or not item:
            raise ValueError('There is no bundled trial package for this radio.')
        path = self.directory / f'{model}.zip'
        if not 0 < path.stat().st_size == item['size'] <= MAX_PACKAGE:
            raise ValueError('The bundled trial package has an unexpected size.')
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != item['sha256']:
            raise ValueError('The bundled trial package checksum does not match.')
        return data
