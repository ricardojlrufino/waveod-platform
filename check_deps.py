"""Fail when a folder's code names something of a folder it may not use (README.md, "Layout of this repository").

    python3 check_deps.py

It reads what git would commit, without comments and docstrings, and reports: an #include, path or import that only a
forbidden folder has, a path that starts at a forbidden folder, its name in quotes, and its *_DIR variable.
Documentation and data files are not read, so the GP-150's texts in waveod's i18n/*.json pass.
"""
import os
import re
import subprocess
import sys

ALLOWED = {'waveod': [], 'wavebox-web': ['waveod'], 'waveod-gp150': ['wavebox-web', 'waveod'],
           'wavebox': ['waveod-gp150', 'wavebox-web', 'waveod'], 'wavebox-desktop': ['wavebox-web', 'waveod']}
VARS = {'WAVEOD_DIR': 'waveod', 'GP150_DIR': 'waveod-gp150', 'WAVEBOX_DIR': 'wavebox', 'WAVEBOX_WEB_DIR': 'wavebox-web',
        'DESKTOP_DIR': 'wavebox-desktop'}

# (file, what it names, why it stays)
EXCEPTIONS = [
    ('waveod/tools/i18n.py', 'GP150_DIR', "optional: the GP-150's screen texts are in waveod's i18n/ catalogues"),
    ('waveod/tools/i18n.py', 'waveod-gp150', 'the same, its default folder'),
    ('wavebox-desktop/tools/factory_stores.py', 'import core', "fx-studio's core (outside this repository), not the GP-150's"),
    ('waveod/tools/check_editor.py', 'import uiemu', "matribox-studio's uiemu (outside this repository), not the GP-150's"),
]

C = ('.c', '.h', '.cpp', '.S', '.ld')
HASH = ('.py', '.sh', '.cmake', '.mk', '.ini', '.yml')
SCRIPT = ('.ts', '.js', '.mjs', '.svelte')
NAMED = ('CMakeLists.txt', 'Makefile', 'Dockerfile', 'CMakePresets.json', 'package.json', 'tsconfig.json')

STRING = r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\''


def strip(path, text):
    """the file without its comments (and Python's docstrings), its lines kept"""
    def blank(m):
        return m[1] if m[1] else '\n' * m[0].count('\n')
    name = os.path.basename(path)
    if path.endswith(C + SCRIPT):
        return re.sub(r'(%s|`(?:\\.|[^`\\])*`)|//[^\n]*|/\*.*?\*/|<!--.*?-->' % STRING, blank, text, flags=re.S)
    if path.endswith('.bat'):
        return re.sub(r'(?im)^\s*(rem\b|::).*$', '', text)
    if path.endswith('.py'):
        text = re.sub(r'(?m)(^\s*)[rbu]?("""|\'\'\')(?:.|\n)*?\2', lambda m: m[1] + '\n' * m[0].count('\n'), text)
    if path.endswith(HASH) or name in ('CMakeLists.txt', 'Makefile', 'Dockerfile'):
        return re.sub(r'(%s)|(?<![$\\{])#[^\n]*' % STRING, blank, text)
    return text


def main():
    root = os.path.dirname(os.path.abspath(__file__))
    files = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard'], cwd=root, capture_output=True, text=True,
                           check=True).stdout.splitlines()
    files = [f for f in files if f.split('/')[0] in ALLOWED and os.path.isfile(os.path.join(root, f))]
    have = set(files)                                   # every file and folder of ours
    modules = {}                                        # Python module name -> folders
    for f in files:
        parts = f.split('/')
        have.update('/'.join(parts[:i]) for i in range(1, len(parts)))
        if f.endswith('.py') and '/third_party/' not in f:
            name = parts[-2] if parts[-1] == '__init__.py' else parts[-1][:-3]
            modules.setdefault(name, set()).add(parts[0])

    def owners(file, ref):
        """the folders that hold what `ref`, written in `file`, names; empty when it is none of ours"""
        ref = ref.rstrip('/')
        near = os.path.normpath(os.path.join(os.path.dirname(file), ref))
        if not ref.startswith('/') and near in have:
            return {near.split('/')[0]}
        parts = [p for p in ref.split('/') if p not in ('', '.', '..')]
        if not parts:
            return set()
        if parts[0] in ALLOWED:
            return {parts[0]}
        rest = '/'.join(parts)
        return {d for d in ALLOWED for base in ('', 'src/', 'studio/') if '%s/%s%s' % (d, base, rest) in have}

    bad = []
    for f in files:
        name = os.path.basename(f)
        if '/third_party/' in f or not (f.endswith(C + HASH + SCRIPT + ('.bat',)) or name in NAMED):
            continue
        own = f.split('/')[0]
        may = {own, *ALLOWED[own]}
        with open(os.path.join(root, f), encoding='utf-8', errors='replace') as h:
            lines = strip(f, h.read()).split('\n')
        for n, line in enumerate(lines, 1):
            found = []                                  # (what, folders)
            inc = re.match(r'\s*#\s*include\s+["<]([^">]+)', line) if f.endswith(C) else None
            if inc:
                found.append((inc[1], owners(f, inc[1])))
            else:
                for ref in re.findall(r'[\w.\-]*/[\w.\-/]*', line):
                    if re.search(r'[A-Za-z]', ref):
                        found.append((ref, owners(f, ref)))
                found += [(v, {d}) for v, d in VARS.items() if re.search(r'\b%s\b' % v, line)]
                if f.endswith('.py'):
                    found += [(q, {q}) for q in re.findall(r'["\']([\w\-]+)["\']', line) if q in ALLOWED]
                    m = re.match(r'\s*(?:from\s+([\w.]+)\s+import|import\s+([\w., ]+))', line)
                    for mod in (m[1] or m[2]).split(',') if m else []:
                        mod = mod.split()[0].split('.')[0] if mod.split('.')[0] else ''
                        found.append(('import ' + mod, modules.get(mod, set())))
            for what, folders in found:
                if folders and not folders & may and not any(f == e[0] and e[1] == what for e in EXCEPTIONS):
                    bad.append('%s:%d: %s is %s\'s' % (f, n, what, ' / '.join(sorted(folders))))
    for b in bad:
        print(b)
    print('%d files, %d %s' % (len(files), len(bad), 'violation' if len(bad) == 1 else 'violations'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
