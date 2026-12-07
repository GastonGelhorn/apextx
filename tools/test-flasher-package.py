#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Smoke-test a packaged flasher with no USB operation or developer PATH."""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dist-dir', type=Path, default=ROOT / 'dist')
    dist = parser.parse_args().dist_dir.resolve()
    mac = sys.platform == 'darwin'
    env = dict(os.environ)
    if mac or sys.platform == 'linux':
        env['PATH'] = '/usr/bin:/bin'
        for key in list(env):
            if key.startswith(('PYTHON', 'DYLD_', 'LD_')):
                del env[key]
    with tempfile.TemporaryDirectory() as folder:
        report = Path(folder) / 'self-test.json'
        if mac:
            archive = dist / f'ApexTX-Flasher-macOS-{platform.machine().lower()}.zip'
            subprocess.run(['ditto', '-x', '-k', str(archive), folder], check=True)
            executable = Path(folder) / 'ApexTX-Flasher.app/Contents/MacOS/ApexTX-Flasher'
            subprocess.run(['codesign', '--verify', '--deep', '--strict',
                            str(Path(folder) / 'ApexTX-Flasher.app')], check=True)
        elif sys.platform == 'linux':
            archive = dist / f'ApexTX-Flasher-Linux-{platform.machine().lower()}.tar.gz'
            with tarfile.open(archive) as bundle: bundle.extractall(folder, filter='data')
            executable = Path(folder) / 'ApexTX-Flasher/ApexTX-Flasher'
        else:
            executable = Path(folder) / 'ApexTX-Flasher.exe'
            shutil.copy2(dist / 'ApexTX-Flasher.exe', executable)
        subprocess.run([str(executable), '--self-test', str(report)],
                       cwd=folder, env=env, check=True, timeout=60)
        result = json.loads(report.read_text())
    assert result['platform'] == sys.platform
    assert result['architecture'] == platform.machine().lower()
    assert result['revision'] == subprocess.check_output(
        ['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    assert result['usb_backend'] and result['dfu_util'] and result['shared_ui']
    if sys.platform == 'linux':
        assert result['native_renderer'] == 'gtkwebkit2'
    assert result['release_client']
    assert result['rf_catalog']
    assert result['maintenance'] and result['audio_installer']
    assert result['rf_transfer'] and result['backup_agent']
    assert result['preview_models'] == ['nb4', 'nb4plus']
    assert result['release_client'] and result['app_updates']
    assert result['app_version'] == (ROOT / 'FLASHER_VERSION').read_text().strip()
    assert result['app_build'] == int((ROOT / 'FLASHER_BUILD').read_text())
    assert result['trial'] == (os.environ.get('APEXTX_TRIAL_BUILD') == '1')
    assert result.get('trial_firmware', False) == bool(result['trial'] and os.environ.get('APEXTX_TRIAL_ARTIFACTS'))
    for name, expected in result['sources'].items():
        assert hashlib.sha256((ROOT / 'tools' / name).read_bytes()).hexdigest() == expected, name
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
