"""Reference cases for src/proto/favorites.ts, made with studio/waveod_studio/favorites.py: records encoded and decoded, and
.wvfav files read. Run from wavebox-web: npm run golden"""
import json, os, struct, sys
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(os.path.dirname(__file__), '..', '..', 'waveod'), 'studio'))
from waveod_studio import favorites as F


def fav(name, menu=4, id_=0x11223344, knobs=None, **kw):
    return dict(name=name, menu=menu, id=id_, knobs=knobs if knobs is not None else [], **kw)


def kn(v, p=''):
    return dict(value=v, param=p)


encode_in = {
    'plain': fav('Crunch', knobs=[kn(0.5, 'Gain'), kn(-2.0, 'Level'), kn(1.5)], index=3, default=True),
    'padded name': fav('  Spaced  ', knobs=[kn(1.0)]),
    'name cut in a character': fav('Ñ' * 10, knobs=[kn(0.0, 'é' * 12)]),
    'name of 16 bytes': fav('abcdefghijklmnop'),
    'name of 17 bytes': fav('abcdefghijklmnopq'),
    'emoji at the cut': fav('abcdefghijklmn😀x'),
    'no knobs': fav('Empty', knobs=[]),
    'forty knobs': fav('Many', knobs=[kn(float(i), 'p%d' % i) for i in range(40)]),
    'negative index and menu 0': fav('Neg', menu=0, index=-5, id_=0),
    'big id': fav('Big', id_=0xFFFFFFFF, index=32767),
    'empty name': fav(''),
    'blank name': fav('   '),
    'no model': fav('Nomodel', menu=-1),
    'param of 15 bytes': fav('P', knobs=[kn(1.0, 'abcdefghijklmno'), kn(2.0, 'abcdefghijklmnop')]),
}
encoded = []
for name, f in encode_in.items():
    try:
        rec, err = F.encode(f), None
    except F.FavoriteError:
        rec, err = None, 'FavoriteError'
    encoded.append(dict(name=name, favorite=f, hex=rec.hex() if rec else None, error=err))


def chunk(tag, body):
    return struct.pack('<BH', tag, len(body)) + body


def rec(chunks, flags=0, version=1):
    return b'WF' + bytes([version, flags]) + b''.join(chunks)


model = chunk(F.TAG_MODEL, struct.pack('<bhI', 5, 2, 0xABCDEF01))
name = chunk(F.TAG_NAME, b'Lead')
knobs = chunk(F.TAG_KNOBS, bytes([3]) + struct.pack('<3f', 1.0, 2.0, 3.0))
names = lambda *ns: chunk(F.TAG_NAMES, b''.join(bytes([len(n)]) + n for n in ns))
good = [e['hex'] for e in encoded if e['hex']]
raw = {
    'minimal': rec([name, model]),
    'knobs and names': rec([name, model, knobs, names(b'A', b'BB', b'CCC')], 1),
    'fewer names than knobs': rec([name, model, knobs, names(b'A')]),
    'more names than knobs': rec([name, model, knobs, names(b'A', b'B', b'C', b'D')]),
    'a name cut by its length': rec([name, model, knobs, chunk(F.TAG_NAMES, bytes([9]) + b'abc')]),
    'a name longer than 15': rec([name, model, knobs, names(b'x' * 20)]),
    'unknown chunk': rec([chunk(99, b'zz'), name, model]),
    'name of 17 bytes is ignored': rec([chunk(F.TAG_NAME, b'a' * 17), model]),
    'name of 16 bytes': rec([chunk(F.TAG_NAME, b'a' * 16), model]),
    'invalid utf-8 name': rec([chunk(F.TAG_NAME, b'ab\xff\xfecd'), model]),
    'cut utf-8 name': rec([chunk(F.TAG_NAME, 'Né'.encode()[:2]), model]),
    'model with extra bytes': rec([name, chunk(F.TAG_MODEL, struct.pack('<bhI', -1, 0, 1) + b'xyz')]),
    'model too short': rec([name, chunk(F.TAG_MODEL, b'123456')]),
    'knobs over 32': rec([name, model, chunk(F.TAG_KNOBS, bytes([33]) + bytes(4 * 33))]),
    'knobs short': rec([name, model, chunk(F.TAG_KNOBS, bytes([3]) + bytes(8))]),
    'knobs empty body': rec([name, model, chunk(F.TAG_KNOBS, b'')]),
    'last chunk cut': rec([name, model]) + struct.pack('<BH', 3, 50) + b'abc',
    'no name': rec([model]),
    'no model': rec([name]),
    'bad magic': b'WX\x01\x00' + name + model,
    'version 2': rec([name, model], version=2),
    'too short': b'WF\x01',
    'empty': b'',
}
for i, h in enumerate(good[:5]):
    raw['encoded %d' % i] = bytes.fromhex(h)
decoded = []
for name_, b in raw.items():
    try:
        d, err = F.decode(b), None
    except F.FavoriteError:
        d, err = None, 'FavoriteError'
    decoded.append(dict(name=name_, hex=b.hex(), favorite=d, error=err))

doc = lambda favs, **kw: json.dumps(dict(format=F.FILE_FORMAT, version=1, favorites=favs, **kw), ensure_ascii=False).encode('utf-8')
one = dict(name='One', default=True, menu=2, index=1, id=7, knobs=[dict(value=0.5, param='Mix')])
files = {
    'valid': doc([one, dict(name='Two', menu=0, id=1)]),
    'no favorites': doc([]),
    'favorites null': json.dumps(dict(format=F.FILE_FORMAT, version=1, favorites=None)).encode(),
    'no favorites key': json.dumps(dict(format=F.FILE_FORMAT, version=1)).encode(),
    'strings for numbers': doc([dict(name='S', menu='3', index='5', id='9', knobs=[dict(value='0.25')])]),
    'a fraction for the menu': doc([dict(name='F', menu=2.7, id=3.9)]),
    'string with a fraction': doc([dict(name='F', menu='2.7', id=3)]),
    'negative id': doc([dict(name='N', menu=1, id=-1)]),
    'id over 32 bits': doc([dict(name='N', menu=1, id=2 ** 33 + 5)]),
    'name missing': doc([dict(menu=1, id=1)]),
    'menu missing': doc([dict(name='M', id=1)]),
    'blank name': doc([dict(name='   ', menu=1, id=1)]),
    'negative menu': doc([dict(name='M', menu=-1, id=1)]),
    'a knob without value': doc([dict(name='K', menu=1, id=1, knobs=[dict(param='x')])]),
    'knobs not a list': doc([dict(name='K', menu=1, id=1, knobs=5)]),
    'a number for the name': doc([dict(name=12, menu=1, id=1)]),
    'wrong format': json.dumps(dict(format='x', version=1, favorites=[])).encode(),
    'wrong version': json.dumps(dict(format=F.FILE_FORMAT, version=2, favorites=[])).encode(),
    'a list': b'[]',
    'not json': b'{nope',
    'not utf-8': b'\xff\xfe{}',
    'one bad among good': doc([one, dict(name='Bad', menu=1)]),
}
read = []
for name_, b in files.items():
    try:
        d, err = F.read_file(b), None
    except F.FavoriteError:
        d, err = None, 'FavoriteError'
    read.append(dict(name=name_, hex=b.hex(), result=d, error=err))

# file_bytes read back
back = [dict(name='Back ç', default=True, menu=1, index=-2, id=0xDEADBEEF, knobs=[dict(value=0.125, param='Ré'), dict(value=-3.5, param='')])]
file_hex = F.file_bytes(back).hex()
json.dump(dict(encoded=encoded, decoded=decoded, read=read, back=back, file_back=json.loads(bytes.fromhex(file_hex))), sys.stdout)
