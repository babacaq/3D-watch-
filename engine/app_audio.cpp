// Вкладка «Звук»: дорожки, обрезка, реверберация, звук телевизора; проигрывание и микс звука при экспорте видео.
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app.h"

namespace eng {

static std::string fmtSec(double s) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f с", s);
    return b;
}

AudioListener App::audioListener() const {
    AudioListener l;
    const Object* cam = scene.find(scene.activeCamera);
    if (cam) {
        l.pos = transformPoint(cam->world, {0, 0, 0});
        l.right = transformDir(cam->world, {1, 0, 0});
    } else {
        l.pos = eye_;
        l.right = Vec3(view_.view.m[0], view_.view.m[4], view_.view.m[8]);
    }
    return l;
}

// Каждый кадр интерфейса. Поток вывода открывается при первом запуске воспроизведения и закрывается, когда долго ничего не играет.
void App::audioTick() {
    const bool has = scene.hasAudio() && exp_.kind == Export::None;
    if (!has || !playing_) {
        if (audio_.running() || audioWantOpen_) {
            audio_.update(MixState(), scene.frameSeconds((float)frameF_), false);
            if (now_ - audioIdleAt_ > 3.0) { audio_.stop(); audioWantOpen_ = false; }
        }
        if (playing_ == false && !has) audioIdleAt_ = std::min(audioIdleAt_, now_ - 10.0);
        return;
    }
    if (!audioWantOpen_ || !audio_.running()) {
        audio_.start();
        audioWantOpen_ = true;
    }
    audioIdleAt_ = now_;
    MixState st;
    scene.buildMix(st, audioListener());
    audio_.update(st, scene.frameSeconds((float)frameF_), true);
}

// ---------- экспорт: звук сцены кладётся в WAV кадр за кадром тем же микшером ----------
int App::audioExportBegin() {
    expHasAudio_ = false;
    expWavPath_.clear();
    if (!scene.hasAudio() || !plat.videoAudio || plat.dataDir.empty()) return 0;
    MixState st;
    scene.buildMix(st, audioListener());
    if (st.empty()) return 0;
    mkdir(plat.dataDir.c_str(), 0755);
    expWavPath_ = plat.dataDir + "/export_audio.wav";
    if (!expWav_.open(expWavPath_)) return 0;
    expMixer_.reset();
    expHasAudio_ = true;
    return 1;
}

void App::audioExportFrame(int index) {
    if (!expHasAudio_) return;
    const double fps = std::max(1, scene.proj.fps);
    const long long a = std::llround(index * (double)kAudioRate / fps), b = std::llround((index + 1) * (double)kAudioRate / fps);
    int n = (int)(b - a);
    if (n <= 0) return;
    MixState st;
    scene.buildMix(st, audioListener());  // положение источников - на этом кадре
    std::vector<float> buf((size_t)n * 2);
    // время шкалы: первый экспортируемый кадр лежит на frameSeconds(first)
    double t0 = scene.frameSeconds((float)exp_.first) + (double)a / kAudioRate;
    expMixer_.render(st, t0, n, buf.data());
    if (!expWav_.write(buf.data(), n)) expHasAudio_ = false;
}

void App::audioExportEnd(bool ok) {
    if (expWavPath_.empty()) return;
    bool wrote = expWav_.close();
    if (ok && expHasAudio_ && wrote && expWav_.frames() > 0 && plat.videoAudio) plat.videoAudio(expWavPath_);
    expHasAudio_ = false;
    expWavPath_.clear();
}

// ---------- звук телевизора ----------
void App::audioVideoSection(Object& o) {
    if (o.video.path.empty()) return;
    sectionLabel("Звук видео");
    struct stat st;
    bool has = stat((o.video.path + ".wav").c_str(), &st) == 0 && st.st_size > 44;
    if (!has) {
        Rect hint = row(44);
        ui.label(hint, "В этом видео нет звука (или оно было добавлено до появления звука). Выберите видео заново, чтобы достать звук.", 11, theme::textDim, 0);
        return;
    }
    Rect t1 = row(38);
    bool on = o.video.audio;
    if (ui.toggle(t1, "Звук из телевизора", on)) { beginEdit(); o.video.audio = on; }
    if (!o.video.audio) return;
    propF(o, "Громкость", [](Object& x) -> float& { return x.video.audioVol; }, 0.f, 2.f, "%.2f", 0);
    Rect t2 = row(38);
    bool sp = o.video.audioSpatial;
    if (ui.toggle(t2, "Громче вблизи, панорама по положению", sp)) { beginEdit(); o.video.audioSpatial = sp; }
    propF(o, "Эффект реверберации", [](Object& x) -> float& { return x.video.audioSend; }, 0.f, 1.f, "%.2f", 0);
    Rect hint = row(34);
    ui.label(hint, scene.reverb.on ? "Реверберация проекта включена: настройки на вкладке «Звук»." : "Чтобы услышать реверберацию, включите её на вкладке «Звук».", 11, theme::textDim, 0);
}

// ---------- вкладка «Звук» ----------
void App::panelAudio(const Rect& r) {
    float S = ui.S;
    ScrollState& sc = scrollAudio_;
    form_.x = r.x + 12 * S; form_.w = r.w - 24 * S; form_.y = r.y + 8 * S - sc.off;
    float top = r.y - sc.off;
    ui.beginScroll(r, sc, contentAudio_);
    const int fps = std::max(1, scene.proj.fps);
    const int cf = curFrame();

    sectionLabel("Звуки и музыка");
    Rect add = row(46);
    if (ui.button(add, "Добавить звук или музыку…", 1, 14)) {
        if (!plat.pickMedia) toast("Выбор файла недоступен на этом устройстве");
        else { jobPurpose_ = 2; plat.pickMedia(2); }
    }
    if (scene.sounds.empty()) {
        Rect hint = row(60);
        ui.label(hint, "Подойдут mp3, m4a, ogg, wav (до 5 минут). Дорожка встаёт на текущий кадр; её можно двигать и обрезать на шкале времени или здесь. Слушать: кнопка Play на шкале. В видео звук попадёт при экспорте.", 11, theme::textDim, 0);
    }
    for (size_t i = 0; i < scene.sounds.size(); i++) {
        const SoundClip& c = scene.sounds[i];
        Rect rr = row(44);
        if (ui.listRow(rr, c.id == selSound_)) selSound_ = c.id;
        std::string title = c.name + (c.mute ? " (выкл.)" : "");
        ui.g.text(ui.g.fit(title, 14 * S, rr.w - 150 * S), rr.x + 12 * S, rr.y + 18 * S, 14 * S, theme::text);
        char d[64];
        std::snprintf(d, sizeof d, "кадр %d · %s", c.start, fmtSec(scene.soundSeconds(c)).c_str());
        ui.g.text(d, rr.x + 12 * S, rr.y + 36 * S, 11 * S, theme::textDim);
    }

    SoundClip* c = scene.findSound(selSound_);
    if (!c && !scene.sounds.empty()) { selSound_ = scene.sounds[0].id; c = &scene.sounds[0]; }
    if (c) {
        const int id = c->id;
        const double fileLen = scene.fileSeconds(*c);
        auto sl = [&](const char* label, float SoundClip::*field, float lo, float hi, const char* fmt) {
            SoundClip* cc = scene.findSound(id);
            if (!cc) return;
            float v = cc->*field;
            Rect rr = row(38);
            auto apply = [this, id, field, lo, hi](float nv) { SoundClip* k = scene.findSound(id); if (!k) return; beginEdit(); k->*field = clampf(nv, lo, hi); };
            if (slide(rr, label, v, lo, hi, fmt, (hi - lo) / std::max(1.f, rr.w / S), apply)) apply(v);
        };
        sectionLabel("Дорожка «" + c->name + "»");
        Rect nm = row(38);
        if (ui.button(nm, "Название: " + c->name, 0, 12.5f)) editText("Название дорожки", c->name, [this, id](const std::string& s) { if (SoundClip* k = scene.findSound(id)) { beginEdit(); k->name = s.empty() ? "Звук" : s; } });

        // время: начало на шкале
        Rect st = row(38);
        float startF = (float)c->start;
        auto applyStart = [this, id](float nv) { SoundClip* k = scene.findSound(id); if (!k) return; beginEdit(); k->start = std::max(0, std::min((int)std::lround(nv), 6000)); };
        if (slide(st, "Начало на шкале, кадр", startF, 0, 0, "%.0f", 0.3f, applyStart)) applyStart(startF);
        Rect b1 = row(40);
        if (ui.button(cell(b1, 0, 2), "Начало = текущий кадр", 0, 12)) { beginEdit(); c->start = cf; }
        if (ui.button(cell(b1, 1, 2), "Разрезать на кадре " + std::to_string(cf), 0, 12)) {
            scene.pushUndo();
            int nid = scene.splitSound(id, cf);
            if (nid < 0) toast("Разрез: поставьте текущий кадр внутри дорожки");
            else { selSound_ = nid; toast("Дорожка разрезана"); }
            return ui.endScroll(), void(contentAudio_ = form_.y - top + 24 * S);
        }

        // обрезка
        Rect hd = row(24);
        ui.label(hd, "Обрезка (файл " + fmtSec(fileLen) + ")", 11.5f, theme::textDim, 0);
        {
            float tin = c->trimIn;
            Rect rr = row(38);
            auto ap = [this, id, fileLen](float nv) { SoundClip* k = scene.findSound(id); if (!k) return; beginEdit(); float hiLim = (k->trimOut > 0 ? k->trimOut : (float)fileLen) - 0.05f; k->trimIn = clampf(nv, 0.f, std::max(0.f, hiLim)); };
            if (slide(rr, "Обрезать начало, с", tin, 0.f, std::max(0.1f, (float)fileLen), "%.2f", std::max(0.1f, (float)fileLen) / std::max(1.f, rr.w / S), ap)) ap(tin);
        }
        {
            float tout = c->trimOut > 0 ? c->trimOut : (float)fileLen;
            Rect rr = row(38);
            auto ap = [this, id, fileLen](float nv) { SoundClip* k = scene.findSound(id); if (!k) return; beginEdit(); k->trimOut = clampf(nv, k->trimIn + 0.05f, (float)fileLen); if (k->trimOut >= (float)fileLen - 0.005f) k->trimOut = 0.f; };
            if (slide(rr, "Конец куска, с", tout, 0.f, std::max(0.1f, (float)fileLen), "%.2f", std::max(0.1f, (float)fileLen) / std::max(1.f, rr.w / S), ap)) ap(tout);
        }
        Rect b2 = row(40);
        double startSec = scene.frameSeconds((float)c->start), curSec = scene.frameSeconds((float)cf);
        double rel = curSec - startSec;  // где курсор внутри дорожки
        bool inside = rel > 0.02 && rel < scene.soundSeconds(*c) - 0.02;
        if (ui.button(cell(b2, 0, 2), "Обрезать слева до курсора", inside ? 0 : 3, 11.5f)) {
            if (inside) { beginEdit(); c->trimIn += (float)rel; c->start = cf; c->fadeIn = 0.f; }
            else toast("Поставьте курсор внутрь дорожки");
        }
        if (ui.button(cell(b2, 1, 2), "Обрезать справа от курсора", inside ? 0 : 3, 11.5f)) {
            if (inside && !c->loop) { beginEdit(); c->trimOut = c->trimIn + (float)rel; c->fadeOut = std::min(c->fadeOut, (float)rel); }
            else toast(c->loop ? "У повторяющейся дорожки конец - конец сцены; отключите повтор" : "Поставьте курсор внутрь дорожки");
        }

        // громкость и фейды
        Rect hd2 = row(24);
        ui.label(hd2, "Громкость", 11.5f, theme::textDim, 0);
        sl("Громкость", &SoundClip::volume, 0.f, 2.f, "%.2f");
        sl("Плавное нарастание, с", &SoundClip::fadeIn, 0.f, 10.f, "%.1f");
        sl("Плавное затухание, с", &SoundClip::fadeOut, 0.f, 10.f, "%.1f");
        Rect t1 = row(38);
        bool lp = c->loop;
        if (ui.toggle(t1, "Повторять до конца сцены", lp)) { beginEdit(); c->loop = lp; }
        Rect t2 = row(38);
        bool mt = c->mute;
        if (ui.toggle(t2, "Выключить дорожку", mt)) { beginEdit(); c->mute = mt; }
        sl("Эффект реверберации", &SoundClip::send, 0.f, 1.f, "%.2f");

        // пространство
        Rect t3 = row(38);
        bool spat = c->spatial;
        if (ui.toggle(t3, "Звук из объекта (панорама, громкость)", spat)) { beginEdit(); c->spatial = spat; }
        if (c->spatial) {
            Rect ob = row(38);
            const Object* so = scene.find(c->object);
            if (ui.button(ob, so ? "Источник: " + so->name : "Выбрать объект-источник…", 0, 12.5f)) {
                std::vector<std::string> names;
                std::vector<int> ids;
                for (auto& op : scene.objects) { names.push_back(op->name); ids.push_back(op->id); }
                pickList("Откуда идёт звук", names, [this, id, ids](int i) { if (i < 0 || i >= (int)ids.size()) return; if (SoundClip* k = scene.findSound(id)) { beginEdit(); k->object = ids[(size_t)i]; } });
            }
            Rect hint = row(34);
            ui.label(hint, "Слышно так, как из активной камеры: справа от камеры - справа, дальше - тише.", 11, theme::textDim, 0);
        }
        Rect b3 = row(40);
        if (ui.button(cell(b3, 0, 2), "Дублировать", 0, 12)) {
            scene.pushUndo();
            SoundClip copy = *c;
            copy.id = 0;
            int nid = scene.addSound(c->path, c->name + " 2");
            if (SoundClip* nc = scene.findSound(nid)) { int keep = nc->id; *nc = copy; nc->id = keep; nc->start = c->start + 6; }
            selSound_ = nid;
            return ui.endScroll(), void(contentAudio_ = form_.y - top + 24 * S);
        }
        if (ui.button(cell(b3, 1, 2), "Удалить дорожку", 2, 12)) {
            scene.pushUndo();
            scene.removeSound(id);
            selSound_ = -1;
            return ui.endScroll(), void(contentAudio_ = form_.y - top + 24 * S);
        }
    }

    // ---- реверберация ----
    sectionLabel("Реверберация (Reverb)");
    ReverbSettings& rv = scene.reverb;
    {
        Rect t = row(38);
        bool on = rv.on;
        if (ui.toggle(t, "Включить реверберацию", on)) { beginEdit(); rv.on = on; }
    }
    if (rv.on) {
        Rect t = row(38);
        bool dy = rv.dynamic;
        if (ui.toggle(t, "Динамическая (по размеру сцены)", dy)) { beginEdit(); rv.dynamic = dy; }
        auto fl = [&](const char* label, float& field, float lo, float hi, const char* fmt) {
            float v = field;
            Rect rr = row(38);
            float* fp = &field;
            auto apply = [this, fp, lo, hi](float nv) { beginEdit(); *fp = clampf(nv, lo, hi); };
            if (slide(rr, label, v, lo, hi, fmt, (hi - lo) / std::max(1.f, rr.w / S), apply)) apply(v);
        };
        if (rv.dynamic) {
            float rt, sz;
            scene.roomEstimate(rt, sz);
            char b[160];
            std::snprintf(b, sizeof b, "Комната по габаритам сцены: затухание около %.1f с, размер ×%.1f. Чем дальше источник от камеры, тем больше отражений.", rt, sz);
            Rect hint = row(48);
            ui.label(hint, b, 11, theme::textDim, 0);
        } else {
            fl("Размер комнаты", rv.room, 0.f, 1.f, "%.2f");
            fl("Время затухания, с", rv.decay, 0.2f, 8.f, "%.1f");
        }
        fl("Глушение высоких", rv.damping, 0.f, 1.f, "%.2f");
        fl("Громкость отражений", rv.wet, 0.f, 1.f, "%.2f");
        fl("Предзадержка, с", rv.predelay, 0.f, 0.2f, "%.3f");
        fl("Ширина стерео", rv.width, 0.f, 1.f, "%.2f");
    }
    {
        float v = scene.masterVolume;
        Rect rr = row(38);
        auto apply = [this](float nv) { beginEdit(); scene.masterVolume = clampf(nv, 0.f, 2.f); };
        if (slide(rr, "Общая громкость", v, 0.f, 2.f, "%.2f", 2.f / std::max(1.f, rr.w / S), apply)) apply(v);
    }
    Rect hint = row(48);
    ui.label(hint, "Звук телевизора настраивается у самого телевизора (вкладка «Объект»). Всё это попадёт в видео MP4 при экспорте.", 11, theme::textDim, 0);
    (void)fps;
    contentAudio_ = form_.y - top + 24 * S;
    ui.endScroll();
}

}  // namespace eng
