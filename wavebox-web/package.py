#!/usr/bin/env python3
"""The web editor as it is published: the page, its README (publish/README.md) and the licences of what is in it. The ZIP and the
site's repository hold the same files.

    python3 package.py               build/release/waveod-studio-web-vVERSION.zip (the version: package.json) and its SHA-256
    python3 package.py --site DIR    also puts the files in DIR, a clone of the site's repository, in place of the last ones
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
WAVEOD = (HERE / os.environ.get('WAVEOD_DIR', '../waveod')).resolve()
PAGE = HERE / 'build/web'
NAME = 'waveod-studio-web'                      # the site's repository, github.com/ricardojlrufino/waveod-studio-web
MARK = '.nojekyll'                              # GitHub Pages serves the files as they are; and DIR is known by it


def collect():
    """{path: bytes} of the published folder"""
    files = {p.relative_to(PAGE).as_posix(): p.read_bytes() for p in PAGE.rglob('*') if p.is_file()}
    files['README.md'] = (HERE / 'publish/README.md').read_bytes()
    files['licenses/waveod.txt'] = (WAVEOD / 'LICENSE').read_bytes()
    files['licenses/barlow-font.txt'] = (WAVEOD / 'assets/fonts/src/OFL.txt').read_bytes()
    return dict(sorted(files.items()))


def write_zip(path, folder, files):
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in files.items():        # one date for all: the same page gives the same ZIP
            info = zipfile.ZipInfo(f'{folder}/{name}', (2026, 1, 1, 0, 0, 0))
            info.compress_type, info.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
            z.writestr(info, data)


def write_site(site, files):
    if not (site / '.git').exists():
        sys.exit(f'{site}: not a git repository')
    old = [p for p in site.iterdir() if p.name != '.git']
    if old and not (site / MARK).exists():
        sys.exit(f'{site}: it has files and no {MARK}: not the site\'s repository')
    for p in old:
        shutil.rmtree(p) if p.is_dir() else p.unlink()
    for name, data in {**files, MARK: b''}.items():
        to = site / name
        to.parent.mkdir(parents=True, exist_ok=True)
        to.write_bytes(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--site', type=Path, metavar='DIR')
    args = ap.parse_args()
    package = json.loads((HERE / 'package.json').read_text('utf-8'))
    subprocess.run(['npm', 'run', 'build'], cwd=HERE, check=True)
    files = collect()
    folder = f"{NAME}-v{package['version']}"
    to = HERE / 'build/release' / f'{folder}.zip'
    write_zip(to, folder, files)
    print(f'{hashlib.sha256(to.read_bytes()).hexdigest()}  {to.relative_to(HERE)}  {to.stat().st_size} bytes, {len(files)} files')
    if args.site:
        write_site(args.site.resolve(), files)
        print(f'{args.site}: the page of v{package["version"]}')


if __name__ == '__main__':
    main()
