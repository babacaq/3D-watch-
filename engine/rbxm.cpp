#include "rbxm.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unordered_map>

#include "geometry.h"
#include "r6.h"

namespace eng {

namespace {

const uint8_t kMagic[14] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, 0x0d, 0x0a, 0x1a, 0x0a};
constexpr size_t kMaxInstances = 200000;
constexpr size_t kMaxValues = 4000000;   // всего значений свойств в файле
constexpr size_t kMaxChunk = 96u * 1024 * 1024;
constexpr size_t kMaxTotal = 192u * 1024 * 1024;

float finite(float v) { return std::isfinite(v) && std::fabs(v) < 1e7f ? v : 0.f; }

void sanitize(RbxCF& c) {
    c.p = Vec3(finite(c.p.x), finite(c.p.y), finite(c.p.z));
    for (float& x : c.r) x = finite(x);
}

// Ортонормированная матрица по паре осей из таблицы «особых» поворотов Roblox.
bool basicRotation(int id, float r[9]) {
    static const float axes[6][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-1, 0, 0}, {0, -1, 0}, {0, 0, -1}};
    if (id < 1 || id > 36) return false;
    const int a = (id - 1) / 6, b = (id - 1) % 6;
    if (a % 3 == b % 3) return false;
    const float* x = axes[a];
    const float* y = axes[b];
    const float z[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
    for (int row = 0; row < 3; row++) { r[row * 3] = x[row]; r[row * 3 + 1] = y[row]; r[row * 3 + 2] = z[row]; }
    return true;
}

// ---------------------------------------------------------------- чтение бинарного формата
struct Rd {
    const uint8_t* p;
    size_t n, at = 0;
    bool ok = true;
    Rd(const uint8_t* d, size_t s) : p(d), n(s) {}
    bool need(size_t k) {
        if (!ok || k > n - at) ok = false;
        return ok;
    }
    uint8_t u8() { return need(1) ? p[at++] : 0; }
    uint32_t u32() {
        if (!need(4)) return 0;
        uint32_t v = (uint32_t)p[at] | ((uint32_t)p[at + 1] << 8) | ((uint32_t)p[at + 2] << 16) | ((uint32_t)p[at + 3] << 24);
        at += 4;
        return v;
    }
    float f32le() {
        uint32_t v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    double f64le() {
        uint64_t a = u32(), b = u32();
        uint64_t v = a | (b << 32);
        double d;
        std::memcpy(&d, &v, 8);
        return d;
    }
    std::string str() {
        uint32_t len = u32();
        if (!need(len)) return std::string();
        std::string s((const char*)p + at, len);
        at += len;
        return s;
    }
    // массив 32-битных слов с чередованием байтов (старший байт первым)
    std::vector<uint32_t> words(size_t count) {
        std::vector<uint32_t> v;
        if (count > n || !need(count * 4)) { ok = false; return v; }
        v.resize(count);
        for (size_t i = 0; i < count; i++)
            v[i] = ((uint32_t)p[at + i] << 24) | ((uint32_t)p[at + count + i] << 16) | ((uint32_t)p[at + 2 * count + i] << 8) | (uint32_t)p[at + 3 * count + i];
        at += count * 4;
        return v;
    }
    static int32_t unzig(uint32_t v) { return (int32_t)(v >> 1) ^ -(int32_t)(v & 1); }
    std::vector<float> floats(size_t count) {
        std::vector<uint32_t> w = words(count);
        std::vector<float> f(w.size());
        for (size_t i = 0; i < w.size(); i++) {
            const uint32_t v = (w[i] >> 1) | (w[i] << 31);  // знаковый бит у Roblox стоит младшим
            std::memcpy(&f[i], &v, 4);
        }
        return f;
    }
    std::vector<int32_t> refs(size_t count) {
        std::vector<uint32_t> w = words(count);
        std::vector<int32_t> r(w.size());
        int64_t acc = 0;
        for (size_t i = 0; i < w.size(); i++) {
            acc += unzig(w[i]);
            r[i] = (int32_t)(uint32_t)acc;
        }
        return r;
    }
};

struct ClassInfo {
    std::string name;
    std::vector<int> items;  // номера объектов в doc.inst
};

void breakCycles(RbxDoc& doc) {
    const int n = (int)doc.inst.size();
    std::vector<int> state((size_t)n, 0);
    for (int i = 0; i < n; i++) {
        std::vector<int> path;
        int c = i;
        while (c >= 0 && state[(size_t)c] == 0) {
            state[(size_t)c] = 1;
            path.push_back(c);
            const int p = doc.inst[(size_t)c].parent;
            if (p >= n) { doc.inst[(size_t)c].parent = -1; break; }
            if (p >= 0 && state[(size_t)p] == 1) { doc.inst[(size_t)c].parent = -1; break; }
            c = doc.inst[(size_t)c].parent;
        }
        for (int k : path) state[(size_t)k] = 2;
    }
}

bool parseBinary(const uint8_t* data, size_t size, RbxDoc& doc, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (size < 32) return fail("файл .rbxm слишком короткий");
    Rd h(data, size);
    h.at = 14;
    if (h.u8() != 0 || h.u8() != 0) return fail("неизвестная версия .rbxm");
    h.u32();
    h.u32();
    h.at = 32;
    std::map<uint32_t, ClassInfo> classes;
    std::unordered_map<int32_t, int> byRef;
    size_t total = 0, values = 0;
    bool ended = false;
    while (!ended && h.at + 16 <= size) {
        char tag[5] = {0};
        std::memcpy(tag, data + h.at, 4);
        h.at += 4;
        const uint32_t comp = h.u32(), raw = h.u32();
        h.u32();
        const size_t stored = comp ? comp : raw;
        if (!h.need(stored)) return fail("файл .rbxm оборван");
        if (raw > kMaxChunk || (total += raw) > kMaxTotal) return fail("файл .rbxm слишком большой");
        std::vector<uint8_t> buf;
        if (comp) {
            const uint8_t* s = data + h.at;
            if (comp >= 4 && s[0] == 0x28 && s[1] == 0xb5 && s[2] == 0x2f && s[3] == 0xfd)
                return fail("этот .rbxm сжат методом ZSTD, его прочитать нельзя: в Roblox Studio сохраните как .rbxmx");
            buf.resize(raw);
            if (!rbxLz4Decompress(s, comp, buf)) return fail("повреждённые сжатые данные в .rbxm");
        } else {
            buf.assign(data + h.at, data + h.at + raw);
        }
        h.at += stored;
        Rd c(buf.data(), buf.size());
        if (std::memcmp(tag, "INST", 4) == 0) {
            const uint32_t cid = c.u32();
            ClassInfo ci;
            ci.name = c.str();
            const uint8_t fmt = c.u8();
            const uint32_t count = c.u32();
            if (!c.ok || count > kMaxInstances || doc.inst.size() + count > kMaxInstances) return fail("повреждённый .rbxm (объекты)");
            const std::vector<int32_t> ids = c.refs(count);
            if (!c.ok) return fail("повреждённый .rbxm (объекты)");
            (void)fmt;
            for (int32_t id : ids) {
                RbxInst in;
                in.cls = ci.name;
                byRef[id] = (int)doc.inst.size();
                ci.items.push_back((int)doc.inst.size());
                doc.inst.push_back(std::move(in));
            }
            classes[cid] = std::move(ci);
        } else if (std::memcmp(tag, "PROP", 4) == 0) {
            const uint32_t cid = c.u32();
            const std::string prop = c.str();
            const uint8_t type = c.u8();
            auto it = classes.find(cid);
            if (!c.ok || it == classes.end()) return fail("повреждённый .rbxm (свойства)");
            const std::vector<int>& items = it->second.items;
            const size_t n = items.size();
            if ((values += n) > kMaxValues) return fail("файл .rbxm слишком большой");
            std::vector<RbxValue> vals(n);
            for (auto& v : vals) v.type = type;
            bool known = true;
            switch (type) {
                case RBX_STRING: for (size_t i = 0; i < n && c.ok; i++) vals[i].s = c.str(); break;
                case RBX_BOOL: for (size_t i = 0; i < n; i++) vals[i].n = c.u8() ? 1 : 0; break;
                case RBX_INT: { auto w = c.words(n); for (size_t i = 0; i < w.size(); i++) vals[i].n = Rd::unzig(w[i]); break; }
                case RBX_TOKEN: { auto w = c.words(n); for (size_t i = 0; i < w.size(); i++) vals[i].n = w[i]; break; }
                case RBX_FLOAT: { auto f = c.floats(n); for (size_t i = 0; i < f.size(); i++) vals[i].n = finite(f[i]); break; }
                case RBX_DOUBLE: for (size_t i = 0; i < n; i++) { const double d = c.f64le(); vals[i].n = std::isfinite(d) ? d : 0; } break;
                case RBX_VECTOR3:
                case RBX_COLOR3: {
                    const auto x = c.floats(n), y = c.floats(n), z = c.floats(n);
                    if (c.ok) for (size_t i = 0; i < n; i++) vals[i].v = Vec3(finite(x[i]), finite(y[i]), finite(z[i]));
                    break;
                }
                case RBX_COLOR3UINT8: {
                    if (c.need(n * 3))
                        for (size_t i = 0; i < n; i++) vals[i].v = Vec3(c.p[c.at + i] / 255.f, c.p[c.at + n + i] / 255.f, c.p[c.at + 2 * n + i] / 255.f);
                    break;
                }
                case RBX_CFRAME: {
                    for (size_t i = 0; i < n && c.ok; i++) {
                        const uint8_t id = c.u8();
                        if (id == 0) for (float& x : vals[i].cf.r) x = c.f32le();
                        else if (!basicRotation(id, vals[i].cf.r)) c.ok = false;
                    }
                    const auto x = c.floats(n), y = c.floats(n), z = c.floats(n);
                    if (c.ok) for (size_t i = 0; i < n; i++) { vals[i].cf.p = Vec3(x[i], y[i], z[i]); sanitize(vals[i].cf); }
                    break;
                }
                case RBX_REF: {
                    const auto r = c.refs(n);
                    for (size_t i = 0; i < r.size(); i++) {
                        auto f = byRef.find(r[i]);
                        vals[i].n = f == byRef.end() ? -1 : f->second;
                    }
                    break;
                }
                default: known = false; break;
            }
            if (!known) continue;   // свойства остальных типов не нужны
            if (!c.ok) return fail("повреждённый .rbxm (свойства)");
            for (size_t i = 0; i < n; i++) doc.inst[(size_t)items[i]].props[prop] = std::move(vals[i]);
        } else if (std::memcmp(tag, "PRNT", 4) == 0) {
            c.u8();
            const uint32_t count = c.u32();
            if (!c.ok || count > kMaxInstances) return fail("повреждённый .rbxm (иерархия)");
            const auto kids = c.refs(count), pars = c.refs(count);
            if (!c.ok) return fail("повреждённый .rbxm (иерархия)");
            for (size_t i = 0; i < kids.size(); i++) {
                auto k = byRef.find(kids[i]);
                auto p = byRef.find(pars[i]);
                if (k != byRef.end()) doc.inst[(size_t)k->second].parent = p == byRef.end() ? -1 : p->second;
            }
        } else if (std::memcmp(tag, "END", 3) == 0) {
            ended = true;
        }
    }
    if (doc.inst.empty()) return fail("в файле .rbxm нет объектов");
    breakCycles(doc);
    return true;
}

// ---------------------------------------------------------------- чтение XML (.rbxmx)
struct XNode {
    std::string tag, name, cls, ref, text;
    std::vector<int> kids;
};

void appendEntity(const char*& s, const char* end, std::string& out) {
    const char* semi = s;
    while (semi < end && semi - s < 12 && *semi != ';') semi++;
    if (semi >= end || *semi != ';') { out += '&'; s++; return; }
    const std::string e(s + 1, semi);
    if (e == "amp") out += '&';
    else if (e == "lt") out += '<';
    else if (e == "gt") out += '>';
    else if (e == "quot") out += '"';
    else if (e == "apos") out += '\'';
    else if (!e.empty() && e[0] == '#') {
        const long cp = e.size() > 1 && (e[1] == 'x' || e[1] == 'X') ? std::strtol(e.c_str() + 2, nullptr, 16) : std::strtol(e.c_str() + 1, nullptr, 10);
        const uint32_t u = cp > 0 && cp < 0x110000 ? (uint32_t)cp : '?';
        if (u < 0x80) out += (char)u;
        else if (u < 0x800) { out += (char)(0xc0 | (u >> 6)); out += (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { out += (char)(0xe0 | (u >> 12)); out += (char)(0x80 | ((u >> 6) & 63)); out += (char)(0x80 | (u & 63)); }
        else { out += (char)(0xf0 | (u >> 18)); out += (char)(0x80 | ((u >> 12) & 63)); out += (char)(0x80 | ((u >> 6) & 63)); out += (char)(0x80 | (u & 63)); }
    } else out.append(s, semi + 1);
    s = semi + 1;
}

bool parseXmlTree(const char* s, const char* end, std::vector<XNode>& nodes) {
    nodes.clear();
    nodes.push_back(XNode());  // общий корень
    std::vector<int> stack = {0};
    auto starts = [&](const char* lit) { const size_t n = std::strlen(lit); return (size_t)(end - s) >= n && std::memcmp(s, lit, n) == 0; };
    auto skipTo = [&](const char* lit) {
        const char* f = std::search(s, end, lit, lit + std::strlen(lit));
        const char* from = s;
        s = f == end ? end : f + std::strlen(lit);
        return std::make_pair(from, f);
    };
    while (s < end) {
        if (*s != '<') {
            if (*s == '&') appendEntity(s, end, nodes[(size_t)stack.back()].text);
            else nodes[(size_t)stack.back()].text += *s++;
            continue;
        }
        if (starts("<!--")) { skipTo("-->"); continue; }
        if (starts("<![CDATA[")) {
            s += 9;
            auto r = skipTo("]]>");
            nodes[(size_t)stack.back()].text.append(r.first, r.second);
            continue;
        }
        if (starts("<?") || starts("<!")) { skipTo(">"); continue; }
        if (starts("</")) {
            skipTo(">");
            if (stack.size() > 1) stack.pop_back();
            continue;
        }
        s++;
        XNode nd;
        while (s < end && *s != ' ' && *s != '>' && *s != '/' && *s != '\n' && *s != '\r' && *s != '\t') nd.tag += *s++;
        bool closed = false;
        while (s < end) {
            while (s < end && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) s++;
            if (s >= end) break;
            if (*s == '>') { s++; break; }
            if (*s == '/') { closed = true; s++; continue; }
            std::string key, val;
            while (s < end && *s != '=' && *s != ' ' && *s != '>' && *s != '/') key += *s++;
            if (s < end && *s == '=') {
                s++;
                if (s < end && (*s == '"' || *s == '\'')) {
                    const char q = *s++;
                    while (s < end && *s != q) {
                        if (*s == '&') appendEntity(s, end, val);
                        else val += *s++;
                    }
                    if (s < end) s++;
                }
            } else if (key.empty()) s++;
            if (key == "name") nd.name = val;
            else if (key == "class") nd.cls = val;
            else if (key == "referent") nd.ref = val;
        }
        if (nodes.size() > 2000000 || stack.size() > 512) return false;
        const int id = (int)nodes.size();
        nodes.push_back(std::move(nd));
        nodes[(size_t)stack.back()].kids.push_back(id);
        if (!closed) stack.push_back(id);
    }
    return true;
}

std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

bool parseXml(const uint8_t* data, size_t size, RbxDoc& doc, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (size > 64u * 1024 * 1024) return fail("файл .rbxmx слишком большой");
    std::vector<XNode> nodes;
    if (!parseXmlTree((const char*)data, (const char*)data + size, nodes)) return fail("повреждённый .rbxmx");
    std::map<std::string, int> byRef;
    struct PendingRef { int inst; std::string prop, ref; };
    std::vector<PendingRef> pending;
    // обход без рекурсии: (узел XML, объект-родитель)
    std::vector<std::pair<int, int>> todo = {{0, -1}};
    while (!todo.empty()) {
        const int xi = todo.back().first, parent = todo.back().second;
        todo.pop_back();
        const XNode& x = nodes[(size_t)xi];
        int self = parent;
        if (x.tag == "Item") {
            if (doc.inst.size() >= kMaxInstances) return fail("файл .rbxmx слишком большой");
            RbxInst in;
            in.cls = x.cls;
            in.parent = parent;
            self = (int)doc.inst.size();
            if (!x.ref.empty()) byRef[x.ref] = self;
            for (int k : x.kids) {
                if (nodes[(size_t)k].tag != "Properties") continue;
                for (int pi : nodes[(size_t)k].kids) {
                    const XNode& p = nodes[(size_t)pi];
                    if (p.name.empty()) continue;
                    auto child = [&](const char* tag, float def) {
                        for (int c : p.kids) if (nodes[(size_t)c].tag == tag) return finite((float)std::strtod(nodes[(size_t)c].text.c_str(), nullptr));
                        return def;
                    };
                    const std::string t = trimmed(p.text);
                    RbxValue v;
                    if (p.tag == "string" || p.tag == "ProtectedString" || p.tag == "BinaryString") v = RbxValue::str(p.text);
                    else if (p.tag == "bool") v = RbxValue::boolean(t == "true");
                    else if (p.tag == "int" || p.tag == "int64") { v.type = RBX_INT; v.n = (double)std::strtoll(t.c_str(), nullptr, 10); }
                    else if (p.tag == "float" || p.tag == "double") v = RbxValue::number(finite((float)std::strtod(t.c_str(), nullptr)));
                    else if (p.tag == "token") v = RbxValue::token((int)std::strtol(t.c_str(), nullptr, 10));
                    else if (p.tag == "Vector3") v = RbxValue::vec(Vec3(child("X", 0), child("Y", 0), child("Z", 0)));
                    else if (p.tag == "Color3") { v.type = RBX_COLOR3; v.v = Vec3(child("R", 0), child("G", 0), child("B", 0)); }
                    else if (p.tag == "Color3uint8") {
                        const uint32_t u = (uint32_t)std::strtoul(t.c_str(), nullptr, 10);
                        v = RbxValue::color8(Vec3(((u >> 16) & 255) / 255.f, ((u >> 8) & 255) / 255.f, (u & 255) / 255.f));
                    } else if (p.tag == "CoordinateFrame") {
                        static const char* names[9] = {"R00", "R01", "R02", "R10", "R11", "R12", "R20", "R21", "R22"};
                        RbxCF cf;
                        cf.p = Vec3(child("X", 0), child("Y", 0), child("Z", 0));
                        for (int q = 0; q < 9; q++) cf.r[q] = child(names[q], cf.r[q]);
                        v = RbxValue::cframe(cf);
                    } else if (p.tag == "Ref") {
                        pending.push_back({self, p.name, t});
                        v = RbxValue::ref(-1);
                    } else continue;
                    in.props[p.name] = std::move(v);
                }
            }
            doc.inst.push_back(std::move(in));
        }
        for (size_t k = x.kids.size(); k-- > 0;) {
            const std::string& tag = nodes[(size_t)x.kids[k]].tag;
            if (tag == "Item" || tag == "roblox") todo.push_back({x.kids[k], self});
        }
    }
    for (const PendingRef& r : pending) {
        auto f = byRef.find(r.ref);
        if (f != byRef.end()) doc.inst[(size_t)r.inst].props[r.prop].n = f->second;
    }
    if (doc.inst.empty()) return fail("в файле .rbxmx нет объектов");
    return true;
}

// ---------------------------------------------------------------- запись
struct Wr {
    std::vector<uint8_t> b;
    void u8(uint8_t v) { b.push_back(v); }
    void u32(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
    void f32le(float f) {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        u32(v);
    }
    void str(const std::string& s) {
        u32((uint32_t)s.size());
        b.insert(b.end(), s.begin(), s.end());
    }
    void words(const std::vector<uint32_t>& v) {
        for (int shift = 24; shift >= 0; shift -= 8)
            for (uint32_t x : v) b.push_back((uint8_t)(x >> shift));
    }
    static uint32_t zig(int32_t v) { return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31); }
    void floats(const std::vector<float>& f) {
        std::vector<uint32_t> w(f.size());
        for (size_t i = 0; i < f.size(); i++) {
            uint32_t v;
            std::memcpy(&v, &f[i], 4);
            w[i] = (v << 1) | (v >> 31);
        }
        words(w);
    }
    void refs(const std::vector<int32_t>& r) {
        std::vector<uint32_t> w(r.size());
        int32_t prev = 0;
        for (size_t i = 0; i < r.size(); i++) {
            w[i] = zig(r[i] - prev);
            prev = r[i];
        }
        words(w);
    }
};

void chunk(std::vector<uint8_t>& out, const char* tag, const std::vector<uint8_t>& body) {
    Wr h;
    for (int i = 0; i < 4; i++) h.u8(i < (int)std::strlen(tag) ? (uint8_t)tag[i] : 0);
    h.u32(0);                       // без сжатия
    h.u32((uint32_t)body.size());
    h.u32(0);
    out.insert(out.end(), h.b.begin(), h.b.end());
    out.insert(out.end(), body.begin(), body.end());
}

// ---------------------------------------------------------------- модель из частей
struct PartInfo {
    int inst = -1;
    RbxCF cf;
    Vec3 size{4, 1.2f, 2};
    Vec3 color{163 / 255.f, 162 / 255.f, 165 / 255.f};
    float transparency = 0;
    int shape = 1;          // 0 шар, 1 блок, 2 цилиндр
};

Vec3 mulR(const float* r, const Vec3& v) {
    return Vec3(r[0] * v.x + r[1] * v.y + r[2] * v.z, r[3] * v.x + r[4] * v.y + r[5] * v.z, r[6] * v.x + r[7] * v.y + r[8] * v.z);
}

std::string simple(const std::string& s) {
    std::string o;
    for (char c : s)
        if (c != ' ' && c != '_' && c != '-' && c != '.') o += (char)std::tolower((unsigned char)c);
    return o;
}

// Геометрия части в пространстве модели (метры).
void partMesh(MeshData& md, const PartInfo& p, int bone) {
    const float s = kR6Stud;
    const Color col(p.color.x, p.color.y, p.color.z, 1.f);
    const Vec3 half(std::max(0.005f, std::fabs(p.size.x) * 0.5f * s), std::max(0.005f, std::fabs(p.size.y) * 0.5f * s), std::max(0.005f, std::fabs(p.size.z) * 0.5f * s));
    const size_t first = md.verts.size();
    if (p.shape == 0) {
        const float r = std::min({half.x, half.y, half.z});
        addSphere(md, Vec3(), Vec3(r, r, r), col, bone, 16, 12);
    } else if (p.shape == 2) {
        addCylinder(md, Vec3(-half.x, 0, 0), Vec3(half.x, 0, 0), std::min(half.y, half.z), std::min(half.y, half.z), col, bone, 18, true);
    } else {
        addBox(md, Vec3(), half, col, bone);
    }
    const Vec3 at = p.cf.p * s;
    for (size_t i = first; i < md.verts.size(); i++) {
        Vertex& v = md.verts[i];
        const Vec3 a = mulR(p.cf.r, Vec3(v.p[0], v.p[1], v.p[2])) + at;
        const Vec3 n = mulR(p.cf.r, Vec3(v.n[0], v.n[1], v.n[2]));
        v.p[0] = a.x; v.p[1] = a.y; v.p[2] = a.z;
        v.n[0] = n.x; v.n[1] = n.y; v.n[2] = n.z;
    }
}

}  // namespace

RbxCF rbxCF(const Vec3& p, const Quat& q) {
    const Mat4 m = fromQuat(normalize(q));
    RbxCF c;
    c.p = p;
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++) c.r[row * 3 + col] = m.at(row, col);
    return c;
}

Quat rbxQuat(const RbxCF& c) {
    Mat4 m;
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++) m.at(row, col) = c.r[row * 3 + col];
    Vec3 t, s;
    Quat q;
    decompose(m, t, q, s);
    return q;
}

std::vector<std::vector<int>> RbxDoc::children() const {
    std::vector<std::vector<int>> kids(inst.size());
    for (size_t i = 0; i < inst.size(); i++)
        if (inst[i].parent >= 0 && inst[i].parent < (int)inst.size()) kids[(size_t)inst[i].parent].push_back((int)i);
    return kids;
}

bool rbxLz4Decompress(const uint8_t* src, size_t n, std::vector<uint8_t>& out) {
    size_t ip = 0, op = 0;
    const size_t cap = out.size();
    auto extend = [&](size_t& len) {
        uint8_t b = 255;
        while (b == 255) {
            if (ip >= n) return false;
            b = src[ip++];
            len += b;
            if (len > cap + n) return false;
        }
        return true;
    };
    while (ip < n) {
        const uint8_t token = src[ip++];
        size_t lit = token >> 4;
        if (lit == 15 && !extend(lit)) return false;
        if (lit > n - ip || lit > cap - op) return false;
        if (lit) std::memcpy(out.data() + op, src + ip, lit);
        ip += lit;
        op += lit;
        if (ip >= n) break;   // последний блок: только буквы
        if (n - ip < 2) return false;
        const size_t off = (size_t)src[ip] | ((size_t)src[ip + 1] << 8);
        ip += 2;
        if (off == 0 || off > op) return false;
        size_t len = token & 15;
        if (len == 15 && !extend(len)) return false;
        len += 4;
        if (len > cap - op) return false;
        for (size_t i = 0; i < len; i++, op++) out[op] = out[op - off];
    }
    return op == cap;
}

bool parseRbx(const uint8_t* data, size_t size, RbxDoc& doc, std::string* err) {
    doc.inst.clear();
    if (data && size >= sizeof kMagic && std::memcmp(data, kMagic, sizeof kMagic) == 0) return parseBinary(data, size, doc, err);
    size_t i = 0;
    if (data && size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) i = 3;
    while (i < size && data[i] <= ' ') i++;
    if (i + 7 < size && data[i] == '<' && (std::memcmp(data + i, "<roblox", 7) == 0 || data[i + 1] == '?')) return parseXml(data + i, size - i, doc, err);
    if (err) *err = "это не файл Roblox (.rbxm или .rbxmx)";
    return false;
}

std::vector<uint8_t> writeRbxm(const RbxDoc& doc) {
    std::map<std::string, std::vector<int>> classes;
    for (size_t i = 0; i < doc.inst.size(); i++) classes[doc.inst[i].cls].push_back((int)i);
    std::vector<uint8_t> out(kMagic, kMagic + sizeof kMagic);
    Wr h;
    h.u8(0); h.u8(0);
    h.u32((uint32_t)classes.size());
    h.u32((uint32_t)doc.inst.size());
    h.u32(0); h.u32(0);
    out.insert(out.end(), h.b.begin(), h.b.end());
    uint32_t cid = 0;
    for (const auto& c : classes) {
        Wr w;
        w.u32(cid++);
        w.str(c.first);
        w.u8(0);
        w.u32((uint32_t)c.second.size());
        w.refs(std::vector<int32_t>(c.second.begin(), c.second.end()));
        chunk(out, "INST", w.b);
    }
    cid = 0;
    for (const auto& c : classes) {
        std::map<std::string, uint8_t> props;  // у всех объектов класса должен быть одинаковый набор свойств
        for (int i : c.second)
            for (const auto& p : doc.inst[(size_t)i].props) props.emplace(p.first, p.second.type);
        for (const auto& pr : props) {
            std::vector<RbxValue> vals;
            for (int i : c.second) {
                const RbxValue* v = doc.inst[(size_t)i].get(pr.first.c_str());
                RbxValue x;
                if (v && v->type == pr.second) x = *v;
                else { x.type = pr.second; if (pr.second == RBX_REF) x.n = -1; }
                vals.push_back(std::move(x));
            }
            Wr w;
            w.u32(cid);
            w.str(pr.first);
            w.u8(pr.second);
            const size_t n = vals.size();
            std::vector<float> a(n), b(n), d(n);
            std::vector<uint32_t> u(n);
            switch (pr.second) {
                case RBX_STRING: for (const auto& v : vals) w.str(v.s); break;
                case RBX_BOOL: for (const auto& v : vals) w.u8(v.n != 0 ? 1 : 0); break;
                case RBX_INT: for (size_t i = 0; i < n; i++) u[i] = Wr::zig((int32_t)vals[i].n); w.words(u); break;
                case RBX_TOKEN: for (size_t i = 0; i < n; i++) u[i] = (uint32_t)vals[i].n; w.words(u); break;
                case RBX_FLOAT: for (size_t i = 0; i < n; i++) a[i] = (float)vals[i].n; w.floats(a); break;
                case RBX_VECTOR3:
                case RBX_COLOR3:
                    for (size_t i = 0; i < n; i++) { a[i] = vals[i].v.x; b[i] = vals[i].v.y; d[i] = vals[i].v.z; }
                    w.floats(a); w.floats(b); w.floats(d);
                    break;
                case RBX_COLOR3UINT8:
                    for (int k = 0; k < 3; k++)
                        for (const auto& v : vals) {
                            const float x = k == 0 ? v.v.x : k == 1 ? v.v.y : v.v.z;
                            w.u8((uint8_t)(clampf(x, 0.f, 1.f) * 255.f + 0.5f));
                        }
                    break;
                case RBX_CFRAME:
                    for (const auto& v : vals) {
                        w.u8(0);
                        for (float x : v.cf.r) w.f32le(x);
                    }
                    for (size_t i = 0; i < n; i++) { a[i] = vals[i].cf.p.x; b[i] = vals[i].cf.p.y; d[i] = vals[i].cf.p.z; }
                    w.floats(a); w.floats(b); w.floats(d);
                    break;
                case RBX_REF: {
                    std::vector<int32_t> r;
                    for (const auto& v : vals) r.push_back((int32_t)v.n);
                    w.refs(r);
                    break;
                }
                default: continue;
            }
            chunk(out, "PROP", w.b);
        }
        cid++;
    }
    {
        Wr w;
        w.u8(0);
        w.u32((uint32_t)doc.inst.size());
        std::vector<int32_t> kids, pars;
        for (size_t i = doc.inst.size(); i-- > 0;) {  // дети добавлены после родителей: в обратном порядке они идут раньше
            kids.push_back((int32_t)i);
            pars.push_back((int32_t)doc.inst[i].parent);
        }
        w.refs(kids);
        w.refs(pars);
        chunk(out, "PRNT", w.b);
    }
    const char* tail = "</roblox>";
    chunk(out, "END", std::vector<uint8_t>(tail, tail + 9));
    return out;
}

bool rbxIsPart(const std::string& c) {
    return c == "Part" || c == "MeshPart" || c == "WedgePart" || c == "CornerWedgePart" || c == "TrussPart" || c == "SpawnLocation" ||
           c == "Seat" || c == "VehicleSeat" || c == "UnionOperation" || c == "IntersectOperation" || c == "SkateboardPlatform";
}

bool rbxHasParts(const RbxDoc& doc) {
    for (const auto& i : doc.inst) if (rbxIsPart(i.cls)) return true;
    return false;
}

std::vector<int> rbxSequences(const RbxDoc& doc) {
    std::vector<int> v;
    for (size_t i = 0; i < doc.inst.size(); i++)
        if (doc.inst[i].cls == "KeyframeSequence") v.push_back((int)i);
    return v;
}

std::unique_ptr<Model> rbxToModel(const RbxDoc& doc, const std::string& name, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return std::unique_ptr<Model>(); };
    std::vector<PartInfo> parts;
    std::vector<int> partOf(doc.inst.size(), -1);
    for (size_t i = 0; i < doc.inst.size(); i++) {
        const RbxInst& in = doc.inst[i];
        if (!rbxIsPart(in.cls)) continue;
        if (parts.size() >= 4000) return fail("слишком много частей в файле (больше 4000)");
        PartInfo p;
        p.inst = (int)i;
        if (const RbxValue* v = in.get("CFrame")) p.cf = v->cf;
        const RbxValue* sz = in.get("size");
        if (!sz) sz = in.get("Size");
        if (sz) p.size = sz->v;
        if (const RbxValue* v = in.get("Color3uint8")) p.color = v->v;
        else if (const RbxValue* c = in.get("Color")) p.color = c->v;
        if (const RbxValue* v = in.get("Transparency")) p.transparency = (float)v->n;
        if (in.cls == "Part") if (const RbxValue* v = in.get("shape")) p.shape = (int)v->n;
        sanitize(p.cf);
        p.size = Vec3(std::min(2048.f, std::fabs(finite(p.size.x))), std::min(2048.f, std::fabs(finite(p.size.y))), std::min(2048.f, std::fabs(finite(p.size.z))));
        partOf[i] = (int)parts.size();
        parts.push_back(p);
    }
    if (parts.empty()) return fail(rbxSequences(doc).empty() ? "в файле Roblox нет частей (Part)" : "в файле только анимация, без частей");

    const int N = (int)parts.size();
    std::vector<int> par(N, -1), weld(N, -1);
    std::vector<RbxCF> c0((size_t)N);
    std::vector<bool> joint((size_t)N, false);
    auto refPart = [&](const RbxInst& in, const char* a) {
        const RbxValue* v = in.get(a);
        if (!v) return -1;
        const int id = (int)v->n;
        return id >= 0 && id < (int)partOf.size() ? partOf[(size_t)id] : -1;
    };
    bool rig = false;
    for (const RbxInst& in : doc.inst) {
        const bool motor = in.cls == "Motor6D" || in.cls == "Motor";
        if (motor || in.cls == "Weld" || in.cls == "Snap" || in.cls == "WeldConstraint") {
            const bool wc = in.cls == "WeldConstraint";
            const int a = refPart(in, wc ? "Part0Internal" : "Part0"), b = refPart(in, wc ? "Part1Internal" : "Part1");
            if (a < 0 || b < 0 || a == b) continue;
            if (motor) {
                if (par[(size_t)b] >= 0) continue;
                bool cycle = false;
                for (int q = a, g = 0; q >= 0 && g <= N; q = par[(size_t)q], g++) if (q == b) cycle = true;
                if (cycle) continue;
                par[(size_t)b] = a;
                if (const RbxValue* v = in.get("C0")) c0[(size_t)b] = v->cf;
                joint[(size_t)a] = joint[(size_t)b] = true;
                rig = true;
            } else if (weld[(size_t)b] < 0) weld[(size_t)b] = a;
        }
    }

    // персонажи Roblox смотрят вдоль -Z: разворачиваем к камере (как встроенный R6)
    if (rig) {
        float lx = 0, rx = 0;
        bool hasL = false, hasR = false;
        for (const PartInfo& p : parts) {
            const std::string n = simple(doc.inst[(size_t)p.inst].name());
            if (n == "leftarm" || n == "leftupperarm") { lx = p.cf.p.x; hasL = true; }
            if (n == "rightarm" || n == "rightupperarm") { rx = p.cf.p.x; hasR = true; }
        }
        if (hasL && hasR && lx < rx) {
            auto turn = [](RbxCF& c) {
                c.p.x = -c.p.x;
                c.p.z = -c.p.z;
                for (int col = 0; col < 3; col++) { c.r[col] = -c.r[col]; c.r[6 + col] = -c.r[6 + col]; }
            };
            // точки суставов считаются из C0 в осях части, поэтому достаточно повернуть сами части
            for (PartInfo& p : parts) turn(p.cf);
        }
    }

    auto m = std::make_unique<Model>();
    m->name = name;
    const float s = kR6Stud;

    if (rig) {
        // суставы: части, участвующие в Motor6D (не больше, чем влезает в скин)
        std::vector<int> nodeOf((size_t)N, -1);
        std::vector<Vec3> pivot;
        std::vector<int> order;
        std::vector<bool> placed((size_t)N, false);
        for (int i = 0; i < N; i++) {
            if (!joint[(size_t)i]) continue;
            std::vector<int> chain;
            for (int q = i; q >= 0 && !placed[(size_t)q] && (int)chain.size() <= N; q = par[(size_t)q]) chain.push_back(q);
            for (size_t k = chain.size(); k-- > 0;) { placed[(size_t)chain[k]] = true; order.push_back(chain[k]); }
        }
        for (int i : order) {
            if ((int)m->nodes.size() >= kMaxJoints) break;
            const PartInfo& p = parts[(size_t)i];
            const int pp = par[(size_t)i];
            Vec3 pos = p.cf.p * s;
            if (pp >= 0) pos = (parts[(size_t)pp].cf.p + mulR(parts[(size_t)pp].cf.r, c0[(size_t)i].p)) * s;
            Node nd;
            nd.name = doc.inst[(size_t)p.inst].name();
            nd.parent = pp >= 0 ? nodeOf[(size_t)pp] : -1;
            nd.t = nd.parent >= 0 ? pos - pivot[(size_t)nd.parent] : pos;
            nodeOf[(size_t)i] = (int)m->nodes.size();
            m->nodes.push_back(nd);
            pivot.push_back(pos);
        }
        const int joints = (int)m->nodes.size();
        Node body;
        body.name = "Body";
        for (int i = 0; i < N; i++) {
            const PartInfo& p = parts[(size_t)i];
            if (p.transparency > 0.98f) continue;
            int q = i, g = 0;
            while (q >= 0 && nodeOf[(size_t)q] < 0 && g++ <= N) q = weld[(size_t)q] >= 0 ? weld[(size_t)q] : par[(size_t)q];
            const int bone = q >= 0 && nodeOf[(size_t)q] >= 0 ? nodeOf[(size_t)q] : 0;
            if (m->meshes.size() >= 256) {   // очень много частей: остальные добавляются в последний меш
                partMesh(m->meshes.back(), p, bone);
                continue;
            }
            MeshData md;
            md.skin = 0;
            md.roughness = 0.6f;
            md.name = doc.inst[(size_t)p.inst].name();
            partMesh(md, p, bone);
            body.meshes.push_back((int)m->meshes.size());
            m->meshes.push_back(std::move(md));
        }
        if (m->meshes.empty()) return fail("все части в файле прозрачные");
        m->nodes.push_back(body);
        Skin sk;
        for (int j = 0; j < joints; j++) {
            sk.joints.push_back(j);
            sk.invBind.push_back(translate(pivot[(size_t)j] * -1.f));
        }
        m->skins.push_back(sk);
    } else {
        Node root;
        root.name = name;
        m->nodes.push_back(root);
        size_t shown = 0;
        for (const PartInfo& p : parts) shown += p.transparency <= 0.98f;
        if (!shown) return fail("все части в файле прозрачные");
        if (shown > 256) {   // сотни частей одним мешем, иначе слишком много вызовов отрисовки
            MeshData md;
            md.roughness = 0.6f;
            md.name = name;
            for (const PartInfo& p : parts)
                if (p.transparency <= 0.98f) partMesh(md, p, -1);
            m->nodes[0].meshes.push_back(0);
            m->meshes.push_back(std::move(md));
        } else {
            for (const PartInfo& p : parts) {
                if (p.transparency > 0.98f) continue;
                Node nd;
                nd.name = doc.inst[(size_t)p.inst].name();
                nd.parent = 0;
                nd.t = p.cf.p * s;
                nd.r = rbxQuat(p.cf);
                PartInfo local = p;
                local.cf = RbxCF();
                MeshData md;
                md.roughness = 0.6f;
                md.name = nd.name;
                partMesh(md, local, -1);
                nd.meshes.push_back((int)m->meshes.size());
                m->meshes.push_back(std::move(md));
                m->nodes.push_back(nd);
            }
        }
    }
    m->finalize();
    return m;
}

}  // namespace eng
