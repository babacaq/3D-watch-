// Проверка перевода интерфейса: каждая русская строка из словаря даёт английскую, числа подставляются, русский не меняется.
#include <cstdio>
#include <fstream>
#include <regex>
#include <sstream>

#include "i18n.h"

using namespace eng;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : ".";
    CHECK(i18nEntries() > 1000, "dictionary size %d", i18nEntries());
    // 1. русский режим: без изменений
    setLang(Lang::RU);
    CHECK(tr("Материал") == "Материал", "ru identity");
    setLang(Lang::EN);
    CHECK(tr("Материал") == "Material", "got '%s'", tr("Материал").c_str());
    CHECK(tr("Hello 123") == "Hello 123", "latin untouched");
    CHECK(tr("") == "", "empty");
    // 2. все строки из кода
    int total = 0, left = 0;
    std::ostringstream names;
    const char* files[] = {"app.cpp","app_audio.cpp","app_home.cpp","app_library.cpp","app_material.cpp","app_minui.cpp","app_panels.cpp","app_project.cpp","app_quick.cpp","app_settings.cpp","app_ui.cpp","ui.cpp","scene.cpp","app_blocks.cpp","app_fx.cpp","app_clips.cpp","app_graph.cpp","app_shot.cpp","app_roblox.cpp","rbxm.cpp","rbxm_scene.cpp","glb_export.cpp"};
    for (const char* fn : files) {
        std::ifstream f(root + "/engine/" + fn);
        if (!f) continue;
        std::string line;
        std::regex re("\"((?:[^\"\\\\]|\\\\.)*)\"");
        while (std::getline(f, line)) {
            auto p = line.find("//");
            if (p != std::string::npos && line.find('"') > p) continue;
            for (auto it = std::sregex_iterator(line.begin(), line.end(), re); it != std::sregex_iterator(); ++it) {
                std::string s = (*it)[1];
                size_t q;
                while ((q = s.find("\\n")) != std::string::npos) s.replace(q, 2, "\n");
                while ((q = s.find("\\\"")) != std::string::npos) s.replace(q, 2, "\"");
                if (!hasCyrillic(s)) continue;
                total++;
                std::string e = tr(s);
                if (hasCyrillic(e)) {
                    if (s == "Русский" || s == "Язык / Language") continue;  // названия языков остаются как есть
                    // клавиатурные ряды остаются русскими
                    if (s.find("йцукен") != std::string::npos || s.find("фывапр") != std::string::npos || s.find("ячсмит") != std::string::npos) continue;
                    left++;
                    if (left < 15) printf("  untranslated: %s -> %s\n", s.c_str(), e.c_str());
                }
            }
        }
    }
    CHECK(total > 500, "scanned %d strings", total);
    CHECK(left == 0, "%d of %d strings still have Cyrillic", left, total);
    // 3. строки с числами
    CHECK(!hasCyrillic(tr("Кадр 12")), "frame n: '%s'", tr("Кадр 12").c_str());
    std::string a = tr("Вставлено ключей: 2"), b = tr("Вставлено ключей: 17");
    CHECK(!hasCyrillic(a) && a.find('2') != std::string::npos && b.find("17") != std::string::npos, "numeric: '%s' '%s'", a.c_str(), b.c_str());
    // 4. кэш и обратное переключение
    setLang(Lang::RU);
    CHECK(tr("Материал") == "Материал", "back to ru");
    setLang(Lang::EN);
    CHECK(tr("Материал") == "Material", "en again");
    printf(fails ? "i18n FAILED %d\n" : "i18n tests OK (%d strings)\n", fails ? fails : total);
    return fails ? 1 : 0;
}
