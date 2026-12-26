#!/usr/bin/env python3
"""The GP-150's effects into waveod-desktop's effects folder: effects_helper.py ZIP FOLDER, ZIP "" = downloaded.

repo.json beside this file says where the package is and what it must be: a .vfx is native code that the program runs, so
a package with another SHA-256 is refused. Each line written is the state (platform/desktop/setup.c).
"""
import hashlib
import io
import json
import os
import re
import sys
import urllib.request
import zipfile

WANTED = re.compile(r'[^/\\:]+\.vfx|CAB/[^/\\:]+\.(wav|tsv)')


def say(state, **more):
    print(json.dumps(dict(state=state, **more), separators=(',', ':')), flush=True)


def download(url, size):
    got = io.BytesIO()
    say('downloading', done=0, total=size)
    with urllib.request.urlopen(url, timeout=30) as r:
        while got.tell() <= size:
            part = r.read(1 << 16)
            if not part:
                break
            got.write(part)
            say('downloading', done=got.tell(), total=size)
    return got.getvalue()


def main(path, folder):
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'repo.json'), encoding='utf-8') as f:
        repo = json.load(f)
    if path:
        with open(path, 'rb') as f:
            data = f.read(repo['size'] + 1)
    else:
        data = download(repo['url'], repo['size'])
    if hashlib.sha256(data).hexdigest() != repo['sha256']:
        return say('error', error='checksum')
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for name in z.namelist():
            if not WANTED.fullmatch(name):
                continue
            to = os.path.join(folder, *name.split('/'))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with open(to + '.part', 'wb') as f:
                f.write(z.read(name))
            os.replace(to + '.part', to)
    say('done')


if __name__ == '__main__':
    try:
        main(*sys.argv[1:3])
    except Exception as e:      # the page shows it
        say('error', error=str(e))
