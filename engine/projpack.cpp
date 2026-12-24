#include "projpack.h"

#include <dirent.h>
#include <sys/stat.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

#include "scene.h"

namespace eng {

static const size_t kMaxTotal = (size_t)350 * 1024 * 1024;

static void p16(std::vector<uint8_t>& v, uint32_t x) { v.push_back(x & 255); v.push_back((x >> 8) & 255); }
static void p32(std::vector<uint8_t>& v, uint32_t x) { p16(v, x & 0xFFFF); p16(v, x >> 16); }
static uint32_t g16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static uint32_t g32(const uint8_t* p) { return g16(p) | (g16(p + 2) << 16); }

bool zipWrite(const std::vector<PackFile>& files, std::vector<uint8_t>& out) {
    out.clear();
    struct Ent { std::string name; uint32_t crc, csize, usize, off; uint16_t method; };
    std::vector<Ent> ents;
    for (const PackFile& f : files) {
        if (f.data.size() > 0xFFFFFFF0u) return false;
        Ent e;
        e.name = f.name;
        e.usize = (uint32_t)f.data.size();
        e.crc = (uint32_t)crc32(0L, f.data.empty() ? (const Bytef*)"" : f.data.data(), (uInt)f.data.size());
        std::vector<uint8_t> comp;
        e.method = 0;
        if (!f.data.empty()) {
            z_stream z;
            std::memset(&z, 0, sizeof z);
            if (deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
            comp.resize(deflateBound(&z, (uLong)f.data.size()));
            z.next_in = (Bytef*)f.data.data();
            z.avail_in = (uInt)f.data.size();
            z.next_out = comp.data();
            z.avail_out = (uInt)comp.size();
            int r = deflate(&z, Z_FINISH);
            size_t n = z.total_out;
            deflateEnd(&z);
            if (r == Z_STREAM_END && n < f.data.size()) { comp.resize(n); e.method = 8; }
        }
        const std::vector<uint8_t>& body = e.method == 8 ? comp : f.data;
        e.csize = (uint32_t)body.size();
        e.off = (uint32_t)out.size();
        p32(out, 0x04034b50); p16(out, 20); p16(out, 0x0800); p16(out, e.method); p16(out, 0); p16(out, 0x2821);
        p32(out, e.crc); p32(out, e.csize); p32(out, e.usize); p16(out, (uint32_t)e.name.size()); p16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), body.begin(), body.end());
        ents.push_back(e);
        if (out.size() > 0xFFFFFF00u) return false;
    }
    uint32_t cdOff = (uint32_t)out.size();
    for (const Ent& e : ents) {
        p32(out, 0x02014b50); p16(out, 20); p16(out, 20); p16(out, 0x0800); p16(out, e.method); p16(out, 0); p16(out, 0x2821);
        p32(out, e.crc); p32(out, e.csize); p32(out, e.usize); p16(out, (uint32_t)e.name.size()); p16(out, 0); p16(out, 0);
        p16(out, 0); p16(out, 0); p32(out, 0); p32(out, e.off);
        out.insert(out.end(), e.name.begin(), e.name.end());
    }
    uint32_t cdSize = (uint32_t)out.size() - cdOff;
    p32(out, 0x06054b50); p16(out, 0); p16(out, 0); p16(out, (uint32_t)ents.size()); p16(out, (uint32_t)ents.size());
    p32(out, cdSize); p32(out, cdOff); p16(out, 0);
    return true;
}

bool zipRead(const std::vector<uint8_t>& zip, std::vector<PackFile>& out, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    out.clear();
    if (zip.size() < 22) return fail("файл не похож на проект PrismLab");
    size_t eocd = std::string::npos;
    for (size_t i = zip.size() - 22 + 1; i-- > 0 && zip.size() - i < 70000;) {
        if (g32(&zip[i]) == 0x06054b50) { eocd = i; break; }
    }
    if (eocd == std::string::npos) return fail("файл не похож на проект PrismLab");
    uint32_t n = g16(&zip[eocd + 10]), cdSize = g32(&zip[eocd + 12]), cdOff = g32(&zip[eocd + 16]);
    if ((size_t)cdOff + cdSize > zip.size()) return fail("файл проекта повреждён");
    size_t p = cdOff, total = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (p + 46 > zip.size() || g32(&zip[p]) != 0x02014b50) return fail("файл проекта повреждён");
        uint32_t method = g16(&zip[p + 10]), crc = g32(&zip[p + 16]), cs = g32(&zip[p + 20]), us = g32(&zip[p + 24]);
        uint32_t nl = g16(&zip[p + 28]), el = g16(&zip[p + 30]), cl = g16(&zip[p + 32]), lo = g32(&zip[p + 42]);
        if (p + 46 + nl > zip.size()) return fail("файл проекта повреждён");
        PackFile f;
        f.name.assign((const char*)&zip[p + 46], nl);
        p += 46 + nl + el + cl;
        if (f.name.empty() || f.name.back() == '/') continue;
        total += us;
        if (total > kMaxTotal) return fail("проект слишком большой");
        if ((size_t)lo + 30 > zip.size() || g32(&zip[lo]) != 0x04034b50) return fail("файл проекта повреждён");
        size_t ds = (size_t)lo + 30 + g16(&zip[lo + 26]) + g16(&zip[lo + 28]);
        if (ds + cs > zip.size()) return fail("файл проекта повреждён");
        f.data.resize(us);
        if (method == 0) {
            if (cs != us) return fail("файл проекта повреждён");
            if (us) std::memcpy(f.data.data(), &zip[ds], us);
        } else if (method == 8) {
            z_stream z;
            std::memset(&z, 0, sizeof z);
            if (inflateInit2(&z, -15) != Z_OK) return fail("не удалось распаковать");
            z.next_in = (Bytef*)&zip[ds];
            z.avail_in = cs;
            z.next_out = f.data.data();
            z.avail_out = us;
            int r = inflate(&z, Z_FINISH);
            bool ok = (r == Z_STREAM_END && z.total_out == us) || (us == 0);
            inflateEnd(&z);
            if (!ok) return fail("файл проекта повреждён");
        } else {
            return fail("неподдерживаемый вид сжатия");
        }
        if (us && (uint32_t)crc32(0L, f.data.data(), (uInt)f.data.size()) != crc) return fail("файл проекта повреждён (не сошлась контрольная сумма)");
        out.push_back(std::move(f));
    }
    return true;
}

// ---------------------------------------------------------------- сцена <-> ZIP
static bool readFile(const std::string& p, std::vector<uint8_t>& d) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    d.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}
static std::string dirName(const std::string& p) { size_t s = p.find_last_of('/'); return s == std::string::npos ? "." : p.substr(0, s); }
static std::string baseName(const std::string& p) { size_t s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1); }
static bool plainName(const std::string& s) { return !s.empty() && s.find('"') == std::string::npos && s.find('\\') == std::string::npos; }

static void replaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) { s.replace(pos, from.size(), to); pos += to.size(); }
}

bool packProject(const Scene& scene, std::vector<uint8_t>& zipOut, std::string* err) {
    std::string json = scene.saveProject();
    std::vector<PackFile> files;
    std::map<std::string, std::string> tokens;  // абсолютный путь -> метка
    std::set<std::string> doneDirs;
    size_t total = 0;
    int bucket = 0;
    auto addFile = [&](const std::string& full, const std::string& token) -> bool {
        if (tokens.count(full)) return true;
        std::vector<uint8_t> d;
        if (!readFile(full, d)) return false;
        total += d.size();
        if (total > kMaxTotal) return false;
        PackFile f;
        f.name = "assets/" + token.substr(6);  // "@pack/k/name" -> "assets/k/name"
        f.data = std::move(d);
        files.push_back(std::move(f));
        tokens[full] = token;
        return true;
    };
    auto addLoose = [&](const std::string& path) {
        if (path.empty() || !plainName(path) || tokens.count(path)) return;
        struct stat st;
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return;
        addFile(path, "@pack/f" + std::to_string(bucket++) + "/" + baseName(path));
    };
    // модели: вся папка (рядом с .gltf лежат .bin и текстуры)
    for (const auto& m : scene.models) {
        const std::string& src = m.source;
        if (src.empty() || src.rfind("prim:", 0) == 0 || !plainName(src)) continue;
        std::string dir = dirName(src);
        if (doneDirs.count(dir)) continue;
        doneDirs.insert(dir);
        int k = bucket++;
        DIR* dp = opendir(dir.c_str());
        if (!dp) continue;
        std::vector<std::string> names;
        while (dirent* e = readdir(dp)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            names.push_back(n);
        }
        closedir(dp);
        std::sort(names.begin(), names.end());
        for (const std::string& n : names) {
            std::string full = dir + "/" + n;
            struct stat st;
            if (!plainName(n) || stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (!addFile(full, "@pack/m" + std::to_string(k) + "/" + n)) { if (err) *err = "проект слишком большой (больше 350 МБ) или файл не читается: " + n; return false; }
        }
    }
    for (const auto& op : scene.objects) {
        const Object& o = *op;
        if (!o.video.path.empty()) {
            addLoose(o.video.path);
            auto it = tokens.find(o.video.path);
            struct stat st;
            // звук видео лежит рядом с пакетом кадров (путь + ".wav"): кладём в ту же папку
            if (it != tokens.end() && stat((o.video.path + ".wav").c_str(), &st) == 0 && S_ISREG(st.st_mode)) addFile(o.video.path + ".wav", it->second + ".wav");
        }
        addLoose(o.blood.maskPath);
        for (const auto& t : o.texSlots) addLoose(t);
        addLoose(o.texOverride);
        for (const auto& k : o.texPathKeys) addLoose(k.path);
        for (const auto& mm : o.meshMat) addLoose(mm.texPath);
    }
    for (const auto& s : scene.sounds) addLoose(s.path);
    if (total > kMaxTotal) { if (err) *err = "проект слишком большой (больше 350 МБ)"; return false; }
    // метки в JSON: пути с .wav для ТВ восстанавливаются сами (путь видео + ".wav"), поэтому метка нужна только основным файлам
    for (const auto& kv : tokens) replaceAll(json, "\"" + kv.first + "\"", "\"" + kv.second + "\"");
    std::vector<PackFile> all;
    PackFile pj; pj.name = "project.json"; pj.data.assign(json.begin(), json.end());
    all.push_back(std::move(pj));
    PackFile mf; mf.name = "manifest.txt";
    std::string mt = "PrismLab project\nname=" + scene.name + "\n";
    mf.data.assign(mt.begin(), mt.end());
    all.push_back(std::move(mf));
    for (auto& f : files) all.push_back(std::move(f));
    if (!zipWrite(all, zipOut)) { if (err) *err = "не удалось собрать файл проекта"; return false; }
    return true;
}

static bool mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            std::string p = path.substr(0, i);
            if (mkdir(p.c_str(), 0755) != 0) { struct stat st; if (stat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false; }
        }
    }
    return true;
}

bool unpackProject(const std::vector<uint8_t>& zip, const std::string& destDir, std::string& jsonOut, std::string& projectName, std::string* err) {
    std::vector<PackFile> files;
    if (!zipRead(zip, files, err)) return false;
    jsonOut.clear();
    projectName.clear();
    bool haveJson = false;
    for (const PackFile& f : files) {
        if (f.name == "project.json") { jsonOut.assign(f.data.begin(), f.data.end()); haveJson = true; }
        else if (f.name == "manifest.txt") {
            std::string t(f.data.begin(), f.data.end());
            size_t a = t.find("name=");
            if (a != std::string::npos) { size_t b = t.find('\n', a); projectName = t.substr(a + 5, b == std::string::npos ? std::string::npos : b - a - 5); }
        }
    }
    if (!haveJson) { if (err) *err = "в файле нет проекта PrismLab"; return false; }
    if (!mkdirs(destDir)) { if (err) *err = "не удалось создать папку для проекта"; return false; }
    for (const PackFile& f : files) {
        if (f.name.rfind("assets/", 0) != 0) continue;
        std::string rel = f.name.substr(7);
        if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos || rel.find('\\') != std::string::npos) continue;  // защита от вредных путей
        std::string full = destDir + "/" + rel;
        if (!mkdirs(dirName(full))) { if (err) *err = "не удалось создать папку"; return false; }
        std::ofstream o(full, std::ios::binary);
        if (!o) { if (err) *err = "не удалось записать файл " + rel; return false; }
        o.write((const char*)f.data.data(), (std::streamsize)f.data.size());
    }
    replaceAll(jsonOut, "\"@pack/", "\"" + destDir + "/");
    return true;
}

}  // namespace eng
