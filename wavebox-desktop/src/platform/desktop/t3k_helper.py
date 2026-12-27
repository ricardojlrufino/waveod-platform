"""TONE3000 for waveod-desktop: the Studio's Select flow (tone3000.py, copied beside this file) run as a child of the
program. usage: t3k_helper.py nam|ir FOLDER. Each change of state goes out as one line of JSON; "fetch ID" on stdin
downloads a model of the picked tone into FOLDER; it ends when stdin does."""
import json
import os
import queue
import sys
import threading

import tone3000 as T3K


# the page TONE3000 sends the popup back to: it closes itself (the editor opened it, so the browser lets it); the text is
# for one that does not
DONE = 'You can close this window.<script>window.close()</script>'


def say(**d):
    sys.stdout.write(json.dumps(d, ensure_ascii=False, separators=(',', ':')) + '\n')
    sys.stdout.flush()


def named(path, name):
    """the file under the model's own name: it is what the effects' menu shows"""
    ext = os.path.splitext(path)[1]
    clean = ''.join(c for c in name if c.isprintable() and c not in '/\\:*?"<>|').strip(' .')[:80]
    if not clean:
        return path
    to = os.path.join(os.path.dirname(path), clean + ext)
    os.replace(path, to)
    return to


def read_into(given):
    """what comes on stdin, in a thread: Windows cannot wait on a pipe for a time"""
    while True:
        data = os.read(0, 256)
        given.put(data)
        if not data:
            return


def main():
    kind, folder = sys.argv[1], sys.argv[2]
    flow = T3K.Flow(kind, folder, api=os.environ.get('WAVEOD_T3K_API') or T3K.API,
                    page_texts=('waveOD', DONE))
    say(state='waiting', url=flow.url)
    seen, line, given = 'waiting', b'', queue.Queue()
    threading.Thread(target=read_into, args=(given,), daemon=True).start()
    while True:
        st = flow.state()
        if st['state'] != seen:
            seen = st['state']
            if 'models' in st:
                st['models'] = [{k: v for k, v in m.items() if k != 'url'} for m in st['models']]
            say(**st)
        try:
            data = given.get(timeout=0.2)
        except queue.Empty:
            continue
        if not data:
            break
        line += data
        while b'\n' in line:
            cmd, line = line.split(b'\n', 1)
            if not cmd.startswith(b'fetch '):
                continue
            try:
                st = flow.state()
                ident = int(cmd[6:])
                path = flow.download(ident)
                models, tone = st['models'], st['tone']
                m = next(m for m in models if m['id'] == ident)
                name = (m['name'] if len(models) > 1 else tone['title']) or m['name']
                path = named(path, name)
                say(state='fetched', name=name, path=path)
            except (T3K.Error, OSError, ValueError, KeyError, StopIteration) as e:
                say(state='fetch_error', error=str(e) or e.__class__.__name__)
    flow.close()


if __name__ == '__main__':
    main()
