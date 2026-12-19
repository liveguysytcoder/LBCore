#!/usr/bin/env python3
"""Regenerates LBBNet/World/BlockSchemaData.cpp: every block state the client knows, plus the
rules that turn blocks saved by older game versions into those states.

Inputs (download once, then run from the project root):
  git clone https://github.com/CloudburstMC/Data                 (Apache-2.0: block_palette.nbt)
  git clone https://github.com/pmmp/BedrockBlockUpgradeSchema    (CC0: upgrade rules)
  python3 tools/gen_block_schema.py Data BedrockBlockUpgradeSchema

Use data matching game-version in Config.h. Every palette hash is checked while generating.
"""
import glob, gzip, json, struct, sys

TYPE = {1: 'b', 3: 'i', 8: 's'}
JTYPE = {'byte': 'b', 'int': 'i', 'string': 's'}

def nbt(b, o, t, e):  # e: struct byte order ('>' palette file, '<' Bedrock disk NBT)
    if t in (1, 2, 3, 4):
        f = {1: 'b', 2: 'h', 3: 'i', 4: 'q'}[t]
        return (struct.unpack_from(e + f, b, o)[0], t), o + struct.calcsize(f)
    if t == 8:
        n = struct.unpack_from(e + 'H', b, o)[0]
        return (b[o + 2:o + 2 + n].decode(), t), o + 2 + n
    if t == 9:
        et, n = b[o], struct.unpack_from(e + 'i', b, o + 1)[0]
        o += 5
        out = []
        for _ in range(n):
            v, o = nbt(b, o, et, e)
            out.append(v)
        return (out, t), o
    if t == 10:
        d = {}
        while True:
            tt = b[o]
            o += 1
            if not tt:
                return (d, t), o
            k, o = nbt(b, o, 8, e)
            d[k[0]], o = nbt(b, o, tt, e)
    raise ValueError('unexpected NBT tag %d' % t)

def val(v):  # (value, nbt type) -> "b0" / "i3" / "seast"
    return TYPE[v[1]] + str(v[0])

def jval(d):
    (t, v), = d.items()
    return JTYPE[t] + str(v)

def states(d):
    return ';'.join('%s=%s' % (k, v) for k, v in d.items())

def block_hash(name, st):
    def s(x):
        x = x.encode()
        return struct.pack('<H', len(x)) + x
    buf = b'\x0a\0\0\x08' + s('name') + s(name) + b'\x0a' + s('states')
    for k in sorted(st):
        v, t = st[k]
        buf += bytes([t]) + s(k) + (struct.pack('<b', v) if t == 1 else struct.pack('<i', v) if t == 3 else s(v))
    h = 0x811c9dc5
    for c in buf + b'\0\0':
        h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h

def palette(data_dir):
    b = gzip.open(data_dir + '/block_palette.nbt').read()
    n = struct.unpack_from('>H', b, 1)[0]
    blocks = nbt(b, 3 + n, b[0], '>')[0][0]['blocks'][0]
    out = {}
    for e in blocks:
        d = e[0]
        name, st = d['name'][0], d['states'][0]
        if block_hash(name, st) != d['network_id'][0] & 0xffffffff and name != 'minecraft:unknown':
            sys.exit('hash mismatch for ' + name)
        out.setdefault(name, []).append(st)
    rows = []
    for name in sorted(out):
        keys = []
        for k in sorted(out[name][0]):
            seen = list(dict.fromkeys(val(st[k]) for st in out[name]))  # first = default
            keys.append('%s=%s' % (k, ','.join(seen)))
        rows.append(name + '|' + ';'.join(keys))
    return rows

def rules(schema_dir):
    """One tab-separated line per rule; 'V' starts a schema."""
    out = []
    for path in sorted(glob.glob(schema_dir + '/nbt_upgrade_schema/*.json')):
        j = json.load(open(path))
        unknown = set(j) - {'maxVersionMajor', 'maxVersionMinor', 'maxVersionPatch', 'maxVersionRevision', 'renamedIds',
                            'renamedProperties', 'addedProperties', 'removedProperties', 'remappedPropertyValues',
                            'remappedPropertyValuesIndex', 'flattenedProperties', 'remappedStates'}
        if unknown:
            sys.exit('%s uses rules this generator does not know: %s' % (path, unknown))
        out.append('V\t%d' % (j['maxVersionMajor'] << 24 | j['maxVersionMinor'] << 16
                              | j['maxVersionPatch'] << 8 | j['maxVersionRevision']))
        def flat(f):
            remap = ','.join('%s=%s' % kv for kv in f.get('flattenedValueRemaps', {}).items())
            return [f['flattenedProperty'], f['prefix'], f['suffix'], remap]
        def line(*f):
            out.append('\t'.join(f))
        for old, new in j.get('renamedIds', {}).items():
            line('I', old, new)
        for name, props in j.get('addedProperties', {}).items():
            for k, v in props.items():
                line('A', name, k, jval(v))
        for name, keys in j.get('removedProperties', {}).items():
            for k in keys:
                line('D', name, k)
        for name, keys in j.get('renamedProperties', {}).items():
            for old, new in keys.items():
                line('N', name, old, new)
        for name, keys in j.get('remappedPropertyValues', {}).items():
            for k, index in keys.items():
                for m in j['remappedPropertyValuesIndex'][index]:
                    line('M', name, k, jval(m['old']), jval(m['new']))
        for name, f in j.get('flattenedProperties', {}).items():
            line('F', name, *flat(f))
        for name, remaps in j.get('remappedStates', {}).items():
            for r in remaps:
                old = states({k: jval(v) for k, v in (r.get('oldState') or {}).items()})
                new = states({k: jval(v) for k, v in (r.get('newState') or {}).items()})
                copied = ','.join(r.get('copiedState', []))
                if 'newName' in r:
                    line('S', name, old, new, copied, r['newName'])
                else:
                    line('S', name, old, new, copied, '', *flat(r['newFlattenedName']))
    return out

def legacy(schema_dir):
    """What each 1.12 name + data value meant."""
    b = open(schema_dir + '/id_meta_to_nbt/1.12.0.bin', 'rb').read()
    o = 0
    def uvar():
        nonlocal o
        r = s = 0
        while True:
            c = b[o]
            o += 1
            r |= (c & 127) << s
            s += 7
            if c < 128:
                return r
    out, version = [], None
    for _ in range(uvar()):
        n = uvar()
        name = b[o:o + n].decode()
        o += n
        for _ in range(uvar()):
            meta = uvar()
            tag = b[o]
            _, o = nbt(b, o + 1, 8, '<')
            d, o = nbt(b, o, tag, '<')
            d = d[0]
            version = d.get('version', (version,))[0]
            out.append('%s\t%d\t%s\t%s' % (name, meta, d['name'][0], states({k: val(v) for k, v in d['states'][0].items()})))
    ids = json.load(open(schema_dir + '/block_legacy_id_map.json'))
    return out, ['%d\t%s' % (i, n) for n, i in sorted(ids.items(), key=lambda x: x[1])], version or 0

def cstr(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\t', '\\t') + '",'

def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    metas, ids, version = legacy(sys.argv[2])
    out = ['// GENERATED by tools/gen_block_schema.py -- do not edit by hand.',
           '// Block palette: CloudburstMC/Data (Apache-2.0). Upgrade rules: pmmp/BedrockBlockUpgradeSchema (CC0).',
           '#include "BlockSchema.h"', '']
    for array, rows in (('kBlockSchema', palette(sys.argv[1])), ('kUpgradeRule', rules(sys.argv[2])),
                        ('kLegacyState', metas), ('kLegacyId', ids)):
        out += ['const char* const %sRows[] = {' % array] + [cstr(r) for r in rows]
        out += ['};', 'const size_t %sRowCount = sizeof(%sRows) / sizeof(%sRows[0]);' % ((array,) * 3), '']
        print(array, len(rows))
    out += ['const int kLegacyStateVersion = %d;' % version, '']
    open('LBBNet/World/BlockSchemaData.cpp', 'w').write('\n'.join(out))

main()
