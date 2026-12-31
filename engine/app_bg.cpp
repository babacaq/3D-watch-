// 4.3: фоновый рендер MP4.
//  - Редактор пишет снимок проекта и файл задания, просит платформу запустить сервис и следит за ходом.
//  - Фоновый процесс: отдельный App без окна открывает снимок и гоняет тот же stepExport(), что и обычный экспорт.
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

#include "app.h"

namespace eng {

namespace {

// Модели, чьи файлы не нашлись: на их месте в кадре пусто.
int missingModels(const Scene& sc) {
    int n = 0;
    for (const auto& m : sc.models) {
        if (m.source.rfind("prim:", 0) == 0) continue;
        if (!m.model || m.model->name == "(не найдена)") n++;
    }
    return n;
}

std::string videoName() {
    char buf[64];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::strftime(buf, sizeof buf, "PrismLab_%Y%m%d_%H%M%S.mp4", &tm);
    return buf;
}

bool writeText(const std::string& path, const std::string& s) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(s.data(), (std::streamsize)s.size());
    f.close();
    return !f.fail();
}

}  // namespace

// Единая точка для кнопок «Видео MP4»: в фоне (если включено и платформа умеет) или на экране.
bool App::exportVideo(int first, int last) {
    if (!settings.bgRender || !plat.bgStart) return startVideoRange(first, last, "");
    if (exporting()) return false;
    if (!scene.find(scene.activeCamera)) { toast("Нет камеры: добавьте камеру"); return false; }
    if (startBackgroundRender(first, last)) return true;
    toast("Фоновый рендер не запустился — рендерю на экране");
    return startVideoRange(first, last, "");
}

bool App::startBackgroundRender(int first, int last) {
    if (plat.dataDir.empty()) return false;
    last = std::max(first, last);
    mkdir(plat.dataDir.c_str(), 0755);
    const std::string dir = plat.dataDir + "/render";
    mkdir(dir.c_str(), 0755);
    const std::string snapshot = dir + "/job.prismlab", job = dir + "/job.txt";
    if (!writeText(snapshot, scene.saveProject())) return false;
    const std::string text = "snapshot=" + snapshot + "\nname=" + videoName() + "\nfirst=" + std::to_string(first) + "\nlast=" + std::to_string(last) +
                             "\nmissing=" + std::to_string(missingModels(scene)) + "\n";
    if (!writeText(job, text)) return false;
    const int total = last - first + 1;
    if (!plat.bgStart(job, total, settings.lang == 1)) return false;
    bgActive_ = true;
    bgCancelSent_ = false;
    bgDone_ = 0;
    bgTotal_ = total;
    bgPollAt_ = -10;
    playing_ = false;
    showBackgroundModal();
    return true;
}

void App::showBackgroundModal() {
    modal_ = Modal();
    modal_.kind = Modal::Progress;
    modal_.title = "Фоновый рендер";
}

void App::cancelBackgroundRender() {
    if (!bgActive_ || bgCancelSent_) return;
    bgCancelSent_ = true;
    if (plat.bgCancel) plat.bgCancel();
    bgPollAt_ = -10;
}

// Строки от платформы: "run\t<готово>\t<всего>", "ok\t<текст>", "fail\t<текст>" или пусто.
void App::pollBackground(double now) {
    if (!plat.bgStatus) return;
    if (now - bgPollAt_ >= 0.3) {
        bgPollAt_ = now;
        const std::string s = plat.bgStatus();
        const size_t a = s.find('\t');
        const std::string kind = s.substr(0, a);
        const std::string rest = a == std::string::npos ? std::string() : s.substr(a + 1);
        if (kind == "run") {
            const size_t b = rest.find('\t');
            bgActive_ = true;   // в том числе после повторного открытия приложения
            bgDone_ = std::atoi(rest.c_str());
            bgTotal_ = b == std::string::npos ? 0 : std::atoi(rest.c_str() + b + 1);
        } else if (kind == "ok" || kind == "fail") {
            bgActive_ = false;
            bgCancelSent_ = false;
            lastExportInfo = rest;
            modal_ = Modal();
            modal_.kind = Modal::Info;
            modal_.title = kind == "ok" ? "Рендер завершён" : "Рендер не выполнен";
            modal_.msg = rest;
        }
    }
    if (bgActive_ && modal_.kind != Modal::Progress) showBackgroundModal();
}

// ---------------------------------------------------------------- фоновый процесс (без окна)
bool App::headlessOpen(const std::string& jobPath, std::string* err) {
    auto fail = [err](const std::string& m) { if (err) *err = m; return false; };
    if (!gl_) return fail("Не удалось запустить графику");
    std::vector<uint8_t> data;
    if (!readWhole(jobPath, data)) return fail("Нет файла задания");
    std::string snapshot, name;
    int first = 1, last = 1, missing = 0;
    const std::string text((const char*)data.data(), data.size());
    for (size_t pos = 0; pos < text.size();) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "snapshot") snapshot = v;
        else if (k == "name") name = v;
        else if (k == "first") first = std::atoi(v.c_str());
        else if (k == "last") last = std::atoi(v.c_str());
        else if (k == "missing") missing = std::atoi(v.c_str());
    }
    if (snapshot.empty() || !readWhole(snapshot, data)) return fail("Нет копии проекта для рендера");
    std::string why;
    if (!scene.loadProject(std::string((const char*)data.data(), data.size()), &why)) return fail("Ошибка проекта: " + why);
    uploadPending();
    if (missingModels(scene) > missing) return fail("Фоновый рендер не нашёл файлы моделей. Выключите «Рендерить в фоне» и повторите");
    home_ = false;
    playing_ = false;
    gotoFrame(scene.proj.frameStart);
    scene.resetEffects();
    scene.simulateTo(scene.proj.frameStart);
    lastExportOk_ = false;
    lastExportInfo.clear();
    if (!startVideoRange(first, last, name)) return fail(!scene.find(scene.activeCamera) ? "Нет камеры" : "Рендер не запустился");
    return true;
}

bool App::headlessStep() {
    if (!gl_ || exp_.kind == Export::None) return false;
    uploadPending();
    stepExport();
    return exp_.kind != Export::None;
}

void App::headlessCancel() {
    if (exp_.kind == Export::None) return;
    if (plat.videoCancel) plat.videoCancel();
    finishExport(false, "Экспорт отменён");
}

void App::headlessProgress(int& done, int& total) const {
    total = std::max(0, exp_.last - exp_.first + 1);
    done = std::max(0, std::min(exp_.index, total));
}

}  // namespace eng
