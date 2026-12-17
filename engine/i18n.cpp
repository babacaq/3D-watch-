#include "i18n.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace eng {

namespace {

const std::pair<const char*, const char*> kEn[] = {
#include "i18n_en.inc"
};

Lang g_lang = Lang::RU;

struct Dict {
    std::unordered_map<std::string, std::string> exact;    // как в коде (с пробелами по краям)
    std::unordered_map<std::string, std::string> trimmed;  // без пробелов по краям
    std::unordered_map<std::string, std::string> numeric;  // числа и %d заменены на \x01
    std::vector<std::pair<std::string, std::string>> frags;  // куски, которые можно менять внутри строки
    std::unordered_map<std::string, std::string> cache;
    std::string ring[8];
    int ringPos = 0;
    bool built = false;
};

Dict& dict() {
    static Dict d;
    return d;
}

bool isCyr(const std::string& s) {
    for (unsigned char c : s)
        if (c == 0xD0 || c == 0xD1) return true;
    return false;
}

std::string trimStr(const std::string& s, size_t* lead = nullptr, size_t* trail = nullptr) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\n' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\n' || s[b - 1] == '\t')) b--;
    if (lead) *lead = a;
    if (trail) *trail = s.size() - b;
    return s.substr(a, b - a);
}

// Заменяет числа на \x01 и складывает их в nums. keyMode: ещё и printf-спецификаторы (%d, %.1f, %s ...)
std::string numNorm(const std::string& s, std::vector<std::string>* nums, bool keyMode) {
    std::string out;
    size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (keyMode && c == '%' && i + 1 < n && s[i + 1] != '%') {
            size_t j = i + 1;
            while (j < n && std::strchr("-+ #0123456789.", s[j])) j++;
            while (j < n && std::strchr("lhzjt", s[j])) j++;
            if (j < n && std::strchr("diuxXfFeEgGsc", s[j])) {
                out += '\x01';
                if (nums) nums->push_back(std::string());
                i = j + 1;
                continue;
            }
        }
        bool neg = c == '-' && i + 1 < n && std::isdigit((unsigned char)s[i + 1]) && (i == 0 || !std::isalnum((unsigned char)s[i - 1]));
        if (std::isdigit(c) || neg) {
            size_t j = i + (neg ? 1 : 0);
            while (j < n && std::isdigit((unsigned char)s[j])) j++;
            if (j + 1 < n && (s[j] == '.' || s[j] == ',') && std::isdigit((unsigned char)s[j + 1])) {
                j++;
                while (j < n && std::isdigit((unsigned char)s[j])) j++;
            }
            out += '\x01';
            if (nums) nums->push_back(s.substr(i, j - i));
            i = j;
            continue;
        }
        out += (char)c;
        i++;
    }
    return out;
}

bool isWordByte(unsigned char c) { return c >= 0x80 || std::isalnum(c); }

void build() {
    Dict& d = dict();
    if (d.built) return;
    d.built = true;
    for (const auto& kv : kEn) {
        std::string k = kv.first, v = kv.second;
        d.exact.emplace(k, v);
        std::string kt = trimStr(k), vt = trimStr(v);
        d.trimmed.emplace(kt, vt);
        std::string nk = numNorm(kt, nullptr, true);
        if (nk.find('\x01') != std::string::npos) d.numeric.emplace(nk, numNorm(vt, nullptr, true));
        // кусок можно менять внутри строки, если он не упирается в буквы по краям
        bool edgeOpen = !k.empty() && (!isWordByte((unsigned char)k.front()) || !isWordByte((unsigned char)k.back()));
        if (edgeOpen && kt.size() >= 3) d.frags.emplace_back(k, v);
    }
    std::sort(d.frags.begin(), d.frags.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
}

std::string translateSlow(const std::string& s) {
    Dict& d = dict();
    auto it = d.exact.find(s);
    if (it != d.exact.end()) return it->second;
    size_t lead, trail;
    std::string t = trimStr(s, &lead, &trail);
    if (t.empty()) return s;
    auto it2 = d.trimmed.find(t);
    if (it2 != d.trimmed.end()) return s.substr(0, lead) + it2->second + s.substr(s.size() - trail);
    // та же строка, но с другими числами
    std::vector<std::string> nums;
    std::string nk = numNorm(t, &nums, false);
    if (nk.find('\x01') != std::string::npos) {
        auto it3 = d.numeric.find(nk);
        if (it3 != d.numeric.end()) {
            const std::string& v = it3->second;
            size_t holes = (size_t)std::count(v.begin(), v.end(), '\x01');
            if (holes == nums.size()) {
                std::string out;
                size_t k = 0;
                for (char c : v) {
                    if (c == '\x01') out += nums[k++];
                    else out += c;
                }
                return s.substr(0, lead) + out + s.substr(s.size() - trail);
            }
        }
    }
    // куски внутри длинной строки
    std::string cur = s;
    for (const auto& f : d.frags) {
        if (!isCyr(cur)) break;
        size_t pos = 0;
        while ((pos = cur.find(f.first, pos)) != std::string::npos) {
            cur.replace(pos, f.first.size(), f.second);
            pos += f.second.size();
        }
    }
    // голые слова и короткие фразы между уже переведёнными кусками
    if (isCyr(cur)) {
        std::string out;
        size_t i = 0;
        while (i < cur.size()) {
            if ((unsigned char)cur[i] == 0xD0 || (unsigned char)cur[i] == 0xD1) {
                // собираем слово из кириллицы и дефисов
                size_t j = i;
                while (j + 1 < cur.size() && (((unsigned char)cur[j] == 0xD0 || (unsigned char)cur[j] == 0xD1) ||
                                              (cur[j] == '-' && j + 1 < cur.size() && ((unsigned char)cur[j + 1] == 0xD0 || (unsigned char)cur[j + 1] == 0xD1)))) {
                    j += cur[j] == '-' ? 1 : 2;
                }
                std::string w = cur.substr(i, j - i);
                auto iw = d.trimmed.find(w);
                out += iw != d.trimmed.end() ? iw->second : w;
                i = j;
            } else {
                out += cur[i++];
            }
        }
        cur = out;
    }
    return cur;
}

}  // namespace

void setLang(Lang l) {
    if (l == g_lang) return;
    g_lang = l;
    dict().cache.clear();
}

Lang lang() { return g_lang; }

bool hasCyrillic(const std::string& s) { return isCyr(s); }

int i18nEntries() { return (int)(sizeof(kEn) / sizeof(kEn[0])); }

const std::string& tr(const std::string& s) {
    if (g_lang == Lang::RU || s.empty() || !isCyr(s)) return s;
    Dict& d = dict();
    build();
    auto it = d.cache.find(s);
    if (it != d.cache.end()) return it->second;
    std::string r = translateSlow(s);
    if (d.cache.size() < 8000) return d.cache.emplace(s, std::move(r)).first->second;
    std::string& slot = d.ring[d.ringPos++ & 7];
    slot = std::move(r);
    return slot;
}

}  // namespace eng
