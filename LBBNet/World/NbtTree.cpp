#include "NbtTree.h"

using namespace std;

namespace {

struct In {
    const uint8_t* d; size_t n; size_t& o; bool ok = true;
    uint64_t le(int k) {
        if (size_t(k) > n - o) { ok = false; o = n; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < k; i++) v |= uint64_t(d[o + i]) << (8 * i);
        o += k;
        return v;
    }
    string bytes(uint64_t k) {
        if (k > n - o) { ok = false; o = n; return ""; }
        string s(reinterpret_cast<const char*>(d + o), size_t(k));
        o += size_t(k);
        return s;
    }
    void payload(Tag& t, int depth) {
        if (depth > 64) { ok = false; return; }
        switch (t.type) {
            case 1: t.i = int8_t(le(1)); break;
            case 2: t.i = int16_t(le(2)); break;
            case 3: case 5: t.i = int32_t(le(4)); break;
            case 4: case 6: t.i = int64_t(le(8)); break;
            case 7: t.s = bytes(le(4)); break;
            case 8: t.s = bytes(le(2)); break;
            case 9: case 11: case 12: {
                t.elemType = t.type == 9 ? uint8_t(le(1)) : (t.type == 11 ? 3 : 4);
                const uint64_t c = le(4);
                if (c > n - o) { ok = false; return; }
                for (uint64_t i = 0; i < c && ok; i++) {
                    Tag e; e.type = t.elemType; payload(e, depth + 1); t.list.push_back(std::move(e));
                }
                break;
            }
            case 10:
                while (ok) {
                    Tag e; e.type = uint8_t(le(1));
                    if (e.type == 0) break;
                    const string name = bytes(le(2));
                    payload(e, depth + 1);
                    t.fields[name] = std::move(e);
                }
                break;
            default: ok = false;
        }
    }
};

void uvar(vector<uint8_t>& o, uint64_t v) {
    while (v >= 0x80) { o.push_back(uint8_t(v) | 0x80); v >>= 7; }
    o.push_back(uint8_t(v));
}
void svar(vector<uint8_t>& o, int64_t v) { uvar(o, (uint64_t(v) << 1) ^ uint64_t(v >> 63)); }
void str(vector<uint8_t>& o, const string& s) { uvar(o, s.size()); o.insert(o.end(), s.begin(), s.end()); }
void fixed(vector<uint8_t>& o, uint64_t v, int k) { for (int i = 0; i < k; i++) o.push_back(uint8_t(v >> (8 * i))); }

void emit(vector<uint8_t>& o, const Tag& t) {
    switch (t.type) {
        case 1: o.push_back(uint8_t(t.i)); break;
        case 2: fixed(o, uint64_t(t.i), 2); break;
        case 3: case 4: svar(o, t.i); break;
        case 5: fixed(o, uint64_t(t.i), 4); break;
        case 6: fixed(o, uint64_t(t.i), 8); break;
        case 7: svar(o, int64_t(t.s.size())); o.insert(o.end(), t.s.begin(), t.s.end()); break;
        case 8: str(o, t.s); break;
        case 9: o.push_back(t.elemType); svar(o, int64_t(t.list.size())); for (const auto& e : t.list) emit(o, e); break;
        case 11: case 12: svar(o, int64_t(t.list.size())); for (const auto& e : t.list) emit(o, e); break;
        case 10:
            for (const auto& [name, e] : t.fields) { o.push_back(e.type); str(o, name); emit(o, e); }
            o.push_back(0);
            break;
        default: break;
    }
}

} // namespace

bool readNbt(const uint8_t* data, size_t size, size_t& offset, Tag& out) {
    if (offset >= size) return false;
    In in{data, size, offset};
    out = Tag();
    out.type = uint8_t(in.le(1));
    in.bytes(in.le(2));
    in.payload(out, 0);
    return in.ok;
}

void writeNetworkNbt(vector<uint8_t>& out, const Tag& root) {
    out.push_back(root.type);
    uvar(out, 0);
    emit(out, root);
}
