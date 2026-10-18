#!/usr/bin/env python3
"""Stage/check/reverse LCD progress diagnostics on the pinned Muse SDK copy."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[2]
PATCH = ROOT / 'bridge/patches/muse-gadget-sdk/lcd-progress.patch'
SOURCE = Path('esp32/components/muse/boards/muse_lcd_bands.c')


def apply_patch(sdk, *flags):
    subprocess.run(['git', 'apply', *flags, str(PATCH)], cwd=sdk, check=True,
                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--reverse', action='store_true')
    args = parser.parse_args()
    sdk = args.sdk.resolve()
    if not sdk.is_dir() or not sdk.is_relative_to(ROOT / 'local/build'):
        parser.error('SDK must be an existing copy under local/build')
    spec = json.loads((ROOT / 'upstream/sources.json').read_text())['muse_sdk']
    archive = ROOT / spec['archive_path']
    if hashlib.sha256(archive.read_bytes()).hexdigest() != spec['archive_sha256']:
        parser.error('Pinned SDK archive hash mismatch')
    with tarfile.open(archive) as tar:
        original = tar.extractfile(str(SOURCE)).read()
    actual = (sdk / SOURCE).read_bytes()
    if actual == original:
        present = False
    else:
        # Reverse in memory using a temporary source-only tree. Do not accept
        # unrelated edits merely because the patch's context happens to match.
        import tempfile
        temp_root = ROOT / 'local/build/tmp'
        temp_root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='lcd-stage-', dir=temp_root) as temp:
            target = Path(temp) / SOURCE
            target.parent.mkdir(parents=True)
            target.write_bytes(actual)
            try:
                apply_patch(Path(temp), '--reverse')
            except subprocess.CalledProcessError:
                parser.error('Unknown LCD source; no files changed')
            if target.read_bytes() != original:
                parser.error('Conflicting LCD edits; no files changed')
        present = True
    if present == (not args.reverse):
        print('Already applied' if present else 'Already absent')
        return
    flags = ['--reverse'] if args.reverse else []
    apply_patch(sdk, '--check', *flags)
    if args.check:
        print('Verified pinned LCD source; patch check passed')
        return
    apply_patch(sdk, *flags)
    print('Reversed LCD progress patch' if args.reverse else 'Applied LCD progress patch')


if __name__ == '__main__':
    main()
