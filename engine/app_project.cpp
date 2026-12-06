// Сохранение проекта: сейчас, переименование, копия в файл (.prismpack) и открытие такого файла.
#include <sys/stat.h>

#include <cstdio>
#include <ctime>
#include <fstream>

#include "app.h"
#include "projpack.h"

namespace eng {

void App::projectMenu() {
    if (home_) return;
    std::string nm = (scene.name.empty() || scene.name == "Untitled") ? "Проект 1" : scene.name;
    pickList("Проект «" + nm + "»",
             {"Сохранить сейчас", "Переименовать…", "Сохранить копию в файл (Загрузки/PrismLab)", "Открыть проект из файла…"},
             [this, nm](int i) {
                 if (i == 0) {
                     saveProjectAs(nm);
                     autoSaveDirty_ = false;
                 } else if (i == 1) {
                     editText("Имя проекта", nm, [this](const std::string& s) {
                         std::string old = scene.name;
                         if (!old.empty() && old != "Untitled" && old != s) {
                             renameProject(old, s);
                             scene.name = s;
                         }
                         saveProjectAs(s);
                     });
                 } else if (i == 2) {
                     exportProjectPack();
                 } else {
                     openProjectFilePicker();
                 }
             },
             {Icon::Save, Icon::Copy, Icon::Folder, Icon::Model});
}

void App::openProjectFilePicker() {
    if (!plat.pickMedia) { toast("Выбор файла недоступен на этом устройстве"); return; }
    jobPurpose_ = 5;
    plat.pickMedia(5);
}

void App::exportProjectPack() {
    if (!plat.saveFile) { toast("Сохранение в файл недоступно на этом устройстве"); return; }
    std::string nm = (scene.name.empty() || scene.name == "Untitled") ? "Проект 1" : scene.name;
    if (!plat.dataDir.empty()) saveProjectAs(nm, true);
    std::vector<uint8_t> zip;
    std::string err;
    if (!packProject(scene, zip, &err)) { toast("Не удалось собрать проект: " + err); return; }
    std::string file = sanitizeName(nm) + ".prismpack";
    if (plat.saveFile(file, zip, "application/zip")) {
        char mb[32];
        std::snprintf(mb, sizeof mb, "%.1f МБ", zip.size() / 1048576.0);
        toast("Проект сохранён в файл «" + file + "» (" + mb + ") в Загрузки/PrismLab");
    } else {
        toast("Не удалось записать файл проекта");
    }
}

bool App::importProjectPack(const std::string& path) {
    std::vector<uint8_t> data;
    if (!readWhole(path, data)) { toast("Не удалось прочитать файл проекта"); return false; }
    std::string dest = plat.dataDir + "/imported/" + std::to_string((long long)std::time(nullptr)) + "_" + std::to_string(importCounter_++);
    mkdir(plat.dataDir.c_str(), 0755);
    mkdir((plat.dataDir + "/imported").c_str(), 0755);
    std::string json, pname, err;
    if (!unpackProject(data, dest, json, pname, &err)) { toast("Не удалось открыть проект: " + err); return false; }
    // свободное имя: «Имя», «Имя (из файла)», «Имя (из файла 2)»…
    std::string base = sanitizeName(pname.empty() ? "Проект из файла" : pname), name = base;
    for (int i = 1; i < 1000; i++) {
        struct stat st;
        if (stat((projectsDir() + "/" + name + ".prismlab").c_str(), &st) != 0) break;
        name = base + (i == 1 ? " (из файла)" : " (из файла " + std::to_string(i) + ")");
    }
    mkdir(projectsDir().c_str(), 0755);
    {
        std::ofstream f(projectsDir() + "/" + name + ".prismlab", std::ios::binary);
        if (!f) { toast("Не удалось сохранить проект"); return false; }
        f.write(json.data(), (std::streamsize)json.size());
    }
    homeDirty_ = true;
    return openProject(name);
}

}  // namespace eng
