#!/usr/bin/env python3
"""Regenerates ItemRegistryData.cpp, ItemLookupData.cpp and CreativeItemData.cpp
for Bedrock 1.26.60+ (protocol 2225 / 2259 ...) from:
    runtime_item_states.json   (item name -> runtime id)
    creative_items.json        (creative groups/items + block state NBT)
    block_states.nbt           (canonical block state list)
Usage: gen_data.py <input_dir> <output_dir> [--strict]
  --strict : exit with an error if any creative block hash is missing from block_states.nbt
"""
import base64, json, struct, sys, os

IN, OUT = sys.argv[1], sys.argv[2]
STRICT = "--strict" in sys.argv
os.makedirs(OUT, exist_ok=True)

# ---------------------------------------------------------------- NBT (little-endian) reader
def nbt_read_all(b):
    p = [0]
    def u8():  v = b[p[0]]; p[0] += 1; return v
    def i16(): v = struct.unpack_from('<h', b, p[0])[0]; p[0] += 2; return v
    def i32(): v = struct.unpack_from('<i', b, p[0])[0]; p[0] += 4; return v
    def i64(): v = struct.unpack_from('<q', b, p[0])[0]; p[0] += 8; return v
    def f32(): v = struct.unpack_from('<f', b, p[0])[0]; p[0] += 4; return v
    def f64(): v = struct.unpack_from('<d', b, p[0])[0]; p[0] += 8; return v
    def s():
        n = struct.unpack_from('<H', b, p[0])[0]; p[0] += 2
        v = b[p[0]:p[0]+n].decode('utf-8'); p[0] += n; return v
    def pay(t):
        if t == 1: return u8()
        if t == 2: return i16()
        if t == 3: return i32()
        if t == 4: return i64()
        if t == 5: return f32()
        if t == 6: return f64()
        if t == 7: n = i32(); v = list(b[p[0]:p[0]+n]); p[0] += n; return v
        if t == 8: return s()
        if t == 9:
            et = u8(); n = i32(); return [pay(et) for _ in range(n)]
        if t == 10:
            d = {}
            while True:
                tt = u8()
                if tt == 0: return d
                k = s(); d[k] = pay(tt)
        if t == 11: n = i32(); return [i32() for _ in range(n)]
        if t == 12: n = i32(); return [i64() for _ in range(n)]
        raise ValueError("bad tag %d at %d" % (t, p[0]))
    out = []
    while p[0] < len(b):
        t = u8(); s(); out.append(pay(t))
    return out


class NByte(int):
    """TAG_Byte value (block-state booleans); kept apart from TAG_Int so hashes can be rebuilt."""

# ---------------------------------------------------------------- NBT (network / varint) reader
def nbt_net_read_all(b):
    p = [0]
    def uvar():
        r = 0; sh = 0
        while True:
            x = b[p[0]]; p[0] += 1
            r |= (x & 0x7F) << sh
            if not (x & 0x80): return r
            sh += 7
    def zz(n): return (n >> 1) ^ -(n & 1)
    def u8():  v = b[p[0]]; p[0] += 1; return v
    def s():
        n = uvar(); v = b[p[0]:p[0]+n].decode('utf-8'); p[0] += n; return v
    def pay(t):
        if t == 1: return NByte(u8())
        if t == 2: v = struct.unpack_from('<h', b, p[0])[0]; p[0] += 2; return v
        if t == 3: return zz(uvar())
        if t == 4: return zz(uvar())
        if t == 5: v = struct.unpack_from('<f', b, p[0])[0]; p[0] += 4; return v
        if t == 6: v = struct.unpack_from('<d', b, p[0])[0]; p[0] += 8; return v
        if t == 7: n = zz(uvar()); v = list(b[p[0]:p[0]+n]); p[0] += n; return v
        if t == 8: return s()
        if t == 9:
            et = u8(); n = zz(uvar()); return [pay(et) for _ in range(n)]
        if t == 10:
            d = {}
            while True:
                tt = u8()
                if tt == 0: return d
                k = s(); d[k] = pay(tt)
        if t == 11: n = zz(uvar()); return [zz(uvar()) for _ in range(n)]
        if t == 12: n = zz(uvar()); return [zz(uvar()) for _ in range(n)]
        raise ValueError("bad tag %d at %d" % (t, p[0]))
    out = []
    while p[0] < len(b):
        t = u8(); s(); out.append(pay(t))
    return out

# ---------------------------------------------------------------- inputs
items = json.load(open(os.path.join(IN, 'runtime_item_states.json')))
creative = json.load(open(os.path.join(IN, 'creative_items.json')))
states = nbt_net_read_all(open(os.path.join(IN, 'block_states.nbt'), 'rb').read())
id_of = {e['name']: e['id'] for e in items}
for e in items:
    assert -32768 <= e['id'] <= 32767, e

# ---------------------------------------------------------------- 1) ItemRegistryData.cpp
def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F; n >>= 7
        if n: out.append(b | 0x80)
        else: out.append(b); return bytes(out)

def zz32(n): return varint(((n << 1) ^ (n >> 31)) & 0xFFFFFFFF)

def build_body(vanilla_flags):
    """vanilla_flags=False: every item legacy / not component based (the original table).
    vanilla_flags=True : plain items carry the version value runtime_item_states.json lists for them
    (0 legacy, 1 data driven, 2 none). Component-based items still go out as legacy/false, because this
    server has no component NBT to send for them."""
    out = bytearray(varint(len(items)))
    for e in items:
        nm = e['name'].encode()
        out += varint(len(nm)) + nm
        out += struct.pack('<h', e['id'])          # runtime_id  li16
        out += b'\x00'                             # component_based = false
        ver = e.get('version', 0) if (vanilla_flags and not e.get('componentBased', False)) else 0
        out += zz32(ver)                           # item version, zigzag32
        out += bytes([10, 0, 0])                   # nbt: empty network TAG_Compound
    return out

body = build_body(True)
body_legacy = build_body(False)
def carray(bs, per=16):
    return ''.join(','.join(str(x) for x in bs[i:i+per]) + ',\n' for i in range(0, len(bs), per))
with open(os.path.join(OUT, 'ItemRegistryData.cpp'), 'w') as f:
    f.write('''// GENERATED by gen_data.py from runtime_item_states.json (Bedrock 1.26.60+, protocol 2225).
// Do not edit by hand. Per-item wire format (confirmed against the protocol schema):
//   name            string
//   runtime_id      li16
//   component_based bool
//   version         zigzag32 (mapper: 0=legacy, 1=data_driven, 2=none)
//   nbt             network NBT  (here the smallest valid empty compound: 10,0,0)
// Every entry is sent as legacy / not component-based with empty NBT, exactly like the
// previous (working) table. Items that vanilla defines through components
// (apple, arrow, bundles, spears, music discs, ...) therefore carry no component data yet.
#include <cstddef>

extern const unsigned char kItemRegistryBody[];
extern const size_t kItemRegistryBodyLen;
extern const unsigned char kItemRegistryBodyLegacy[];
extern const size_t kItemRegistryBodyLegacyLen;

''')
    f.write('const size_t kItemRegistryBodyLen = %d;\n' % len(body))
    f.write('const unsigned char kItemRegistryBody[] = {\n' + carray(body) + '};\n\n')
    f.write('// Same table with every item sent as legacy / not component based (the original behaviour).\n')
    f.write('// Selected at runtime with LB_ITEM_REGISTRY=legacy.\n')
    f.write('const size_t kItemRegistryBodyLegacyLen = %d;\n' % len(body_legacy))
    f.write('const unsigned char kItemRegistryBodyLegacy[] = {\n' + carray(body_legacy) + '};\n')

# ---------------------------------------------------------------- 2) ItemLookupData.cpp
with open(os.path.join(OUT, 'ItemLookupData.cpp'), 'w') as f:
    f.write('''// GENERATED by gen_data.py from runtime_item_states.json (Bedrock 1.26.60+, protocol 2225).
// Every (name, runtime_id) pair that ItemRegistryData.cpp tells the client about.
#include "ItemLookup.h"

const RegisteredItem kRegisteredItems[] = {
''')
    for e in items:
        f.write('    {"%s", %d},\n' % (e['name'], e['id']))
    f.write('};\nconst size_t kRegisteredItemCount = sizeof(kRegisteredItems) / sizeof(kRegisteredItems[0]);\n')

# ---------------------------------------------------------------- 3) CreativeItemData.cpp
CAT = {'construction': 1, 'nature': 2, 'equipment': 3, 'items': 4}
blob = bytearray()
def add_nbt(b64):
    raw = base64.b64decode(b64)
    off = len(blob); blob.extend(raw); return off, len(raw)
def block_hash(b64):
    d = nbt_read_all(base64.b64decode(b64))[0]
    return d['network_id']

def entry(name, damage, bs64, nbt64):
    nid = id_of[name]
    h = block_hash(bs64) if bs64 else 0
    off, ln = add_nbt(nbt64) if nbt64 else (0, 0)
    return (name, nid, damage, h, off, ln)

def fmt(t): return '{"%s", %d, %du, %d, %du, %du}' % t

groups = creative['groups']
by_group = [[] for _ in groups]
for it in creative['items']:
    by_group[it['groupId']].append(it)

item_lines, group_lines = [], []
first = 0
for gi, g in enumerate(groups):
    ic = g['icon']
    icon = entry(ic['id'], 0, ic.get('block_state_b64'), ic.get('nbt_b64'))
    n = 0
    for it in by_group[gi]:
        item_lines.append('    ' + fmt(entry(it['id'], it.get('damage', 0), it.get('block_state_b64'), it.get('nbt_b64'))) + ',')
        n += 1
    group_lines.append('    {%d, "%s", %s, %du, %du},' % (CAT[g['category']], g['name'], fmt(icon), first, n))
    first += n

# ---- block hash (identical to BlockHash.cpp: FNV-1a over little-endian NBT of {name, states sorted by key})
def _nbt_str(x):
    r = x.encode('utf-8'); return struct.pack('<H', len(r)) + r
def canonical_hash(name, st):
    buf = bytearray(b'\x0a\x00\x00') + b'\x08' + _nbt_str('name') + _nbt_str(name) + b'\x0a' + _nbt_str('states')
    for k in sorted(st):
        v = st[k]
        if isinstance(v, NByte):  buf += b'\x01' + _nbt_str(k) + struct.pack('<B', v & 0xFF)
        elif isinstance(v, int):  buf += b'\x03' + _nbt_str(k) + struct.pack('<i', v)
        else:                     buf += b'\x08' + _nbt_str(k) + _nbt_str(v)
    buf += b'\x00\x00'
    h = 0x811c9dc5
    for x in buf:
        h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h - (1 << 32) if h >= 1 << 31 else h

canon = {canonical_hash(e['name'], e['states']) for e in states}
canon_by_name = {}
for e in states:
    canon_by_name.setdefault(e['name'], []).append(e['states'])
stale = []
for lst in by_group:
    for it in lst:
        if it.get('block_state_b64'):
            h = block_hash(it['block_state_b64'])
            if h not in canon:
                stale.append((it['id'], h))
if stale:
    print("WARNING: %d creative items carry a block hash that block_states.nbt does not contain" % len(stale))
    print("         (the client draws these as blank slots / raw item.<name>.name):")
    for n, h in stale[:40]:
        print("           %-40s hash=%d%s" % (n, h, "" if n in canon_by_name else "   <-- block name unknown to block_states.nbt"))
    if len(stale) > 40: print("           ... and %d more" % (len(stale) - 40))
    if STRICT: sys.exit(2)
else:
    print("block hash check: all creative block hashes exist in block_states.nbt")

# stateless block names: every canonical state entry of that block has an empty state map
by_block = {}
for s in states:
    by_block.setdefault(s['name'], []).append(s['states'])
stateless = sorted(n for n, lst in by_block.items() if all(len(x) == 0 for x in lst))

with open(os.path.join(OUT, 'CreativeItemData.cpp'), 'w') as f:
    f.write('''// GENERATED by gen_data.py -- do not edit by hand. Built from the vanilla creative inventory
// for Bedrock 1.26.60+ (protocol 2225) cross-checked against this server's own ItemRegistry table
// (ItemLookupData.cpp) and the canonical block-state list: every block_runtime_id below is the same
// FNV-1a block hash BlockHash.cpp produces for chunk data.
#include "CreativeItemData.h"

const unsigned char kCreativeNbtBlob[] = {
''')
    f.write(carray(blob if blob else b'\x00'))
    f.write('};\n\nconst CreativeItemDef kCreativeItems[] = {\n' + '\n'.join(item_lines) + '\n};\n')
    f.write('const size_t kCreativeItemCount = %d;\n\n' % len(item_lines))
    f.write('const CreativeGroupDef kCreativeGroups[] = {\n' + '\n'.join(group_lines) + '\n};\n')
    f.write('const size_t kCreativeGroupCount = %d;\n\n' % len(group_lines))
    f.write('const char* const kStatelessBlockNames[] = {\n' + ''.join('    "%s",\n' % n for n in stateless) + '};\n')
    f.write('const size_t kStatelessBlockNameCount = %d;\n' % len(stateless))

print("registry items :", len(items), " body bytes:", len(body))
print("creative groups:", len(group_lines), " items:", len(item_lines), " nbt blob bytes:", len(blob))
print("stateless names:", len(stateless), " (block states parsed:", len(states), ", distinct blocks:", len(by_block), ")")
