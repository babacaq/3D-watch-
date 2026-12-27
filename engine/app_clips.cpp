// Дорожка именованных клипов: каждый синий блок - отдельная анимация персонажа (Idle, Run, Attack...).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app.h"

namespace eng {

std::vector<int> tlKeyFrames(const Object& o, int bone, int mesh);      // app_minui.cpp
void tlMoveKeyFrame(Object& o, int from, int to, int bone, int mesh);   // app_minui.cpp

namespace {
std::string clipDur(int frames, int fps) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1fс", (double)frames / std::max(1, fps));
    return b;
}
}  // namespace

void App::newGameClip(int objId) {
    Object* o = scene.find(objId);
    if (!o) return;
    scene.pushUndo();
    autoSaveDirty_ = true;
    playing_ = false;
    const int cid = scene.addGameClip(objId, curFrame());
    o = scene.find(objId);
    if (cid < 0 || !o) { toast("Не хватает места на шкале для нового клипа"); return; }
    for (const auto& c : o->gameClips) if (c.id == cid) {
        clipPick_ = cid; clipSel_ = objId;
        gotoFrame(c.start);
        toast("Новый клип «" + c.name + "»: меняйте позу и ставьте ключи внутри блока");
    }
}

void App::gameClipRename(int objId, int clipId) {
    Object* o = scene.find(objId);
    if (!o) return;
    std::string cur;
    for (const auto& c : o->gameClips) if (c.id == clipId) cur = c.name;
    auto apply = [this, objId, clipId](const std::string& n) {
        if (n.empty()) return;
        scene.pushUndo();
        autoSaveDirty_ = true;
        if (clipId >= 0) scene.renameGameClip(objId, clipId, n);
        else {
            const int id = scene.nameSingleClip(objId, n);
            if (id >= 0) { clipPick_ = id; clipSel_ = objId; }
        }
        scene.evaluate((float)frameF_);
    };
    const std::vector<std::string> quick = {"Idle", "Run", "Walk", "Jump", "Attack_01"};
    std::vector<std::string> items = quick;
    items.push_back("Своё имя...");
    pickList("Имя клипа (так он будет называться в Godot)", items, [this, quick, cur, apply](int i) {
        if (i >= 0 && i < (int)quick.size()) apply(quick[(size_t)i]);
        else editText("Имя клипа", cur, apply);
    });
}

void App::gameClipMenu(int objId, int clipId) {
    Object* o = scene.find(objId);
    if (!o) return;
    if (clipId < 0) {   // ещё один общий блок без имени
        pickList("Блок анимации", {"Переименовать", "Новый клип анимации", "Снять выделение", "Сохранить клип в библиотеку", "Дублировать", "Удалить клип"}, [this, objId](int i) {
            if (i == 4 || i == 5) {   // блок без имени: сначала он получает имя, потом действие
                scene.pushUndo();
                autoSaveDirty_ = true;
                const int cid = scene.nameSingleClip(objId, "Clip_1");
                if (cid < 0) return;
                if (i == 4) { const int nid = scene.duplicateGameClip(objId, cid); if (nid >= 0) clipPick_ = nid; scene.evaluate((float)frameF_); }
                else confirm("Удалить клип?", "Все ключи внутри этого блока будут удалены (можно вернуть отменой).", [this, objId, cid]() {
                    scene.pushUndo();
                    autoSaveDirty_ = true;
                    scene.removeGameClip(objId, cid);
                    clipPick_ = -1;
                    scene.evaluate((float)frameF_);
                }, "Удалить");
                return;
            }
            if (i == 0) gameClipRename(objId, -1);
            else if (i == 1) newGameClip(objId);
            else if (i == 3) librarySave(objId, true, curFrame());
            else clipSel_ = -1;
        }, {Icon::Pencil, Icon::KeyAdd, Icon::Back, Icon::Save, Icon::Layers, Icon::Trash});
        return;
    }
    std::string title = "Клип";
    for (const auto& c : o->gameClips) if (c.id == clipId) title = c.name;
    pickList(title, {"Переименовать", "Продлить на 1 с", "Дублировать", "Новый клип анимации", "Удалить клип", "Снять выделение", "Сохранить клип в библиотеку"}, [this, objId, clipId](int i) {
        Object* ob = scene.find(objId);
        if (!ob) return;
        if (i == 0) gameClipRename(objId, clipId);
        else if (i == 1) {
            for (const auto& c : ob->gameClips) if (c.id == clipId) {
                const int ns = c.start, ne = c.end + std::max(1, scene.proj.fps);
                scene.pushUndo();
                autoSaveDirty_ = true;
                if (!scene.retimeGameClip(objId, clipId, ns, ne)) toast("Дальше мешает соседний клип");
                break;
            }
        } else if (i == 2) {
            scene.pushUndo();
            autoSaveDirty_ = true;
            const int nid = scene.duplicateGameClip(objId, clipId);
            if (nid >= 0) clipPick_ = nid;
        } else if (i == 3) newGameClip(objId);
        else if (i == 4) {
            confirm("Удалить клип?", "Все ключи внутри этого блока будут удалены (можно вернуть отменой).", [this, objId, clipId]() {
                scene.pushUndo();
                autoSaveDirty_ = true;
                scene.removeGameClip(objId, clipId);
                clipPick_ = -1;
            }, "Удалить");
        } else if (i == 6) {
            for (const auto& c : ob->gameClips) if (c.id == clipId) { librarySave(objId, true, c.start); break; }
        } else { clipPick_ = -1; clipSel_ = -1; }
        scene.evaluate((float)frameF_);
    }, {Icon::Pencil, Icon::ChevUp, Icon::Layers, Icon::KeyAdd, Icon::Trash, Icon::Back, Icon::Save});
}

void App::clipsLaneDraw(const FxLaneGeo& q, Object& sel, int kb, int km) {
    Gfx& g = ui.g;
    const float S = ui.S;
    const int fps = std::max(1, scene.proj.fps);
    auto fx = [&](float f) { return q.inL + (f - q.vis0) * q.pxPer; };
    auto frameAt = [&](float xx) { return std::max(q.a, std::min(q.b, (int)std::lround(q.vis0 + (xx - q.inL) / std::max(0.01f, q.pxPer)))); };
    const float by0 = q.trackY + 3 * S, bh = q.trackH - 6 * S;
    const Rect lane(q.areaX, q.trackY, q.areaR - q.areaX, q.trackH);
    const int objId = sel.id;

    const GameClip* pick = nullptr;
    for (const auto& c : sel.gameClips) if (c.id == clipPick_) pick = &c;
    auto diamond = [&](float cx, float cy, float h, const Col& col) {
        g.tri(cx, cy - h, cx + h, cy, cx, cy + h, col);
        g.tri(cx, cy - h, cx - h, cy, cx, cy + h, col);
    };
    auto blockRect = [&](const GameClip& c) {
        float x0 = fx((float)c.start), x1 = fx((float)c.end);
        if (tlZoom_ <= 1.001f) x0 = std::max(x0, q.areaX + q.handleW + 2 * S);
        if (x1 - x0 < 12 * S) x1 = x0 + 12 * S;
        return Rect(x0, by0, x1 - x0, bh);
    };

    // ---- отрисовка ----
    g.pushClip(lane);
    std::vector<int> kf;
    float lastR = q.areaX;
    for (const auto& c : sel.gameClips) {
        const Rect blk = blockRect(c);
        lastR = std::max(lastR, blk.r() + (pick == &c ? q.handleW : 0.f));
        const bool on = pick == &c;
        if (on) g.stroke(blk.inset(-2.5f * S, -2.5f * S), Col(1, 1, 1, 0.30f), 9 * S, 1.4f * S);
        g.rect(blk, on ? Col::hex(0x2566A0) : Col::hex(0x1D4E7A), 6 * S);
        const bool moving = clipDrag_.state == 1 && clipDrag_.objId == objId && clipDragId_ == c.id;
        if (moving) g.stroke(blk.inset(-1.5f * S, -1.5f * S), Col::hex(0xE87D0D), 7 * S, 3.f * S);
        else g.stroke(blk, on ? Col(1, 1, 1, 1) : Col(1, 1, 1, 0.55f), 6 * S, (on ? 1.5f : 1.f) * S);
        // имя и длительность внутри блока
        {
            g.pushClip(blk.inset(3 * S, 0));
            const float fs = 11.f * S;
            const std::string one = c.name + " " + clipDur(c.end - c.start, fps);
            if (g.textWidth(one, fs) <= blk.w - 8 * S) g.text(one, blk.x + 5 * S, blk.y + 13 * S, fs, Col(1, 1, 1, 1));
            else {
                g.text(g.fit(c.name, fs, std::max(10 * S, blk.w - 8 * S)), blk.x + 4 * S, blk.y + 13 * S, fs, Col(1, 1, 1, 1));
                g.text(clipDur(c.end - c.start, fps), blk.x + 4 * S, blk.y + 25 * S, 9.5f * S, Col(1, 1, 1, 0.75f));   // узкий блок: время второй строкой
            }
            g.popClip();
        }
        if (on) {
            for (int f : tlKeyFrames(sel, kb, km)) if (f >= c.start && f <= c.end) kf.push_back(f);
            for (int f : kf) {
                const float xx = fx((float)f);
                if (xx < q.areaX || xx > q.areaR) continue;
                const float cy = blk.y + blk.h * 0.76f;
                if (clipDrag_.state == 4 && clipDrag_.objId == objId && f == clipDrag_.fe0) { diamond(xx, cy, 10.f * S, Col(1, 1, 1, 1)); diamond(xx, cy, 8.f * S, Col::hex(0xE87D0D)); }
                else diamond(xx, cy, 6.f * S, f == q.cf ? Col(1, 1, 1, 0.85f) : Col(1, 1, 1, 0.45f));
            }
        }
        if (ui.record) ui.rects["tl:clip" + std::to_string(c.id)] = blk;
    }
    // ручки обрезки выбранного блока
    Rect earL, earR, blkP;
    if (pick) {
        blkP = blockRect(*pick);
        earL = Rect(blkP.x - q.handleW, blkP.y, q.handleW, blkP.h);
        earR = Rect(blkP.r(), blkP.y, q.handleW, blkP.h);
        auto ear = [&](const Rect& r, bool left) {
            const float ph = std::min(r.h, std::max(24 * S, r.h * 0.7f));
            const Rect p(r.x, r.cy() - ph * 0.5f, r.w, ph);
            g.rect(p, Col(1, 1, 1, 1), 6 * S);
            g.rect(Rect(left ? p.x + p.w * 0.5f : p.x, p.y, p.w * 0.5f, p.h), Col(1, 1, 1, 1), 0);
            const float cx = p.cx(), cy = p.cy(), d = 5.f * S, k = left ? 1.f : -1.f;
            g.line(cx + d * 0.5f * k, cy - d, cx - d * 0.5f * k, cy, 2.f * S, Col(0, 0, 0, 1));
            g.line(cx - d * 0.5f * k, cy, cx + d * 0.5f * k, cy + d, 2.f * S, Col(0, 0, 0, 1));
        };
        ear(earL, true);
        ear(earR, false);
    }
    g.popClip();

    // «+» за последним блоком: новый клип
    const float ps = std::min(bh, 36 * S);
    const Rect plusR(std::max(q.areaX + 2 * S, std::min(lastR + 6 * S, q.areaR - ps - 2 * S)), by0 + (bh - ps) * 0.5f, ps, ps);
    g.rect(plusR, Col::hex(0x5BA4CF), 6 * S);
    g.line(plusR.cx() - ps * 0.24f, plusR.cy(), plusR.cx() + ps * 0.24f, plusR.cy(), 3.2f * S, Col(1, 1, 1, 1));
    g.line(plusR.cx(), plusR.cy() - ps * 0.24f, plusR.cx(), plusR.cy() + ps * 0.24f, 3.2f * S, Col(1, 1, 1, 1));

    // ---- зоны касания (позже зарегистрированные - выше) ----
    std::vector<std::pair<int, uint32_t>> zBlk;
    for (const auto& c : sel.gameClips) zBlk.push_back({c.id, ui.zone(blockRect(c).intersect(lane))});
    uint32_t zL = 0, zR = 0;
    Rect hitL, hitR;
    if (pick) {
        hitL = Rect(earL.x - 6 * S, earL.y, earL.w + 6 * S, earL.h).intersect(lane);
        hitR = Rect(earR.x, earR.y, earR.w + 6 * S, earR.h).intersect(lane);
        zL = ui.zone(hitL);
        zR = ui.zone(hitR);
    }
    auto keyHit = [&](int f) {
        const float cy = blkP.y + blkP.h * 0.76f, hh = 14 * S;
        const float x0 = std::max(fx((float)f) - 13 * S, blkP.x), x1 = std::min(fx((float)f) + 13 * S, blkP.r());
        return Rect(x0, cy - hh, std::max(0.f, x1 - x0), hh * 2).intersect(lane);
    };
    std::vector<std::pair<int, uint32_t>> zDots;
    for (int f : kf) { const float xx = fx((float)f); if (xx >= q.areaX && xx <= q.areaR) zDots.push_back({f, ui.zone(keyHit(f))}); }
    const uint32_t zP = ui.zone(plusR);
    if (ui.record) {
        if (pick) { ui.rects["tl:block"] = blkP; ui.rects["tl:earL"] = hitL; ui.rects["tl:earR"] = hitR; }
        ui.rects["tl:plus"] = plusR;
        for (auto& d : zDots) ui.rects["tl:key" + std::to_string(d.first)] = keyHit(d.first);
    }

    // ---- перетаскивание ----
    if (!ui.pointerDown()) { if (clipDrag_.state != 0) { clipDrag_ = ClipDrag(); clipDragId_ = -1; clipSnap_ = ObjKeys(); scene.resetEffects(); scene.simulateTo(curFrame()); } editStarted_ = false; }
    if (!q.ignore && !ui.blocked && ui.pointerDown() && ui.moved() && ui.axis() == 1 && clipDrag_.state == 0) {
        int st = 0, id = -1;
        uint32_t z = 0;
        if (pick && ui.pressedId(zL)) { st = 2; id = pick->id; z = zL; }
        else if (pick && ui.pressedId(zR)) { st = 3; id = pick->id; z = zR; }
        else for (auto& b : zBlk) if (ui.pressedId(b.second)) { st = 1; id = b.first; z = b.second; }
        if (st) for (const auto& c : sel.gameClips) if (c.id == id) {
            clipDrag_ = ClipDrag();
            clipDrag_.state = st; clipDrag_.objId = objId; clipDrag_.a0 = c.start; clipDrag_.b0 = c.end;
            clipDrag_.acc = q.pxPer;   // масштаб на момент захвата: конец проекта может расти прямо во время переноса
            clipDragId_ = id; clipPick_ = id; clipSel_ = objId;
            clipSnap_ = scene.snapshotKeys(objId);
            beginEdit();
            ui.takeOwner(z);
        }
    }
    // удержание на ромбе ~0.28 с захватывает ключ
    {
        int heldF = -1;
        uint32_t heldZ = 0;
        if (!q.ignore && !ui.blocked && ui.pointerDown() && clipDrag_.state == 0)
            for (auto& d : zDots) if (ui.pressedId(d.second)) { heldF = d.first; heldZ = d.second; }
        if (heldF < 0) { if (!ui.pointerDown() || clipDrag_.state == 0) { keyHoldF_ = -1; keyHoldMoved_ = false; } }
        else if (ui.moved()) keyHoldMoved_ = true;
        else if (keyHoldF_ != heldF) { keyHoldF_ = heldF; keyHoldT0_ = now_; keyHoldMoved_ = false; }
        else if (!keyHoldMoved_ && now_ - keyHoldT0_ >= 0.28) {
            clipDrag_ = ClipDrag();
            clipDrag_.state = 4; clipDrag_.objId = objId; clipDrag_.fe0 = heldF;
            if (pick) { clipDrag_.a0 = pick->start; clipDrag_.b0 = pick->end; }
            clipDragId_ = clipPick_;
            playing_ = false;
            beginEdit();
            ui.takeOwner(heldZ);
        }
        if (!q.ignore && keyHoldMoved_ && heldF >= 0 && clipDrag_.state == 0 && ui.pointerDown()) {
            ui.takeOwner(heldZ);
            const int f = frameAt(ui.px());
            if (f != q.cf) { playing_ = false; gotoFrame(f); }
        }
    }
    if (clipDrag_.state != 0 && clipDrag_.objId == objId && ui.pointerDown() && !q.ignore) {
        ClipDrag& cd = clipDrag_;
        if (cd.state == 4) {   // перенос одного ключа внутри клипа
            const int to = std::max(cd.a0, std::min(frameAt(ui.px()), cd.b0));
            if (to != cd.fe0) { tlMoveKeyFrame(sel, cd.fe0, to, kb, km); cd.fe0 = to; scene.evaluate((float)frameF_); }
        } else {
            const int d = (int)std::lround((ui.px() - ui.downX()) / std::max(0.01f, cd.acc));
            const int snap = std::max(1, (int)std::lround(8 * S / std::max(0.01f, cd.acc)));
            auto toCursor = [&](int f) { return std::abs(f - q.cf) <= snap ? q.cf : f; };
            scene.restoreKeys(objId, clipSnap_);
            if (cd.state == 1) scene.moveGameClip(objId, clipDragId_, toCursor(cd.a0 + d));
            else if (cd.state == 2) scene.retimeGameClip(objId, clipDragId_, std::min(toCursor(cd.a0 + d), cd.b0 - 1), cd.b0);
            else scene.retimeGameClip(objId, clipDragId_, cd.a0, std::max(toCursor(cd.b0 + d), cd.a0 + 1));
            scene.evaluate((float)frameF_);
        }
    }

    // ---- касания ----
    if (!q.ignore) {
        for (auto& b : zBlk) {
            Object* ob = scene.find(objId);
            if (!ob) break;
            for (const auto& c : ob->gameClips) {
                if (c.id != b.first || !ui.tapOn(b.second, blockRect(c).intersect(lane))) continue;
                const bool dbl = blockDoubleTap(3, c.id);
                const int cid = c.id;
                if (clipPick_ != cid) {   // выбрать клип и встать на него, чтобы сразу видеть его позы
                    clipPick_ = cid; clipSel_ = objId;
                    if (q.cf < c.start || q.cf > c.end) { playing_ = false; gotoFrame(c.start); }
                } else clipSel_ = objId;
                if (dbl) gameClipMenu(objId, cid);
                break;
            }
        }
        for (auto& d : zDots) if (ui.tapOn(d.second, keyHit(d.first))) {
            playing_ = false; gotoFrame(d.first);
            tlSel_.clear(); tlSel_.push_back(km >= 0 ? KeyRef{1, km, d.first} : KeyRef{kb >= 0 ? 2 : 0, kb, d.first}); tlSelObj_ = objId;
        }
        if (ui.tapOn(zP, plusR)) newGameClip(objId);
    }
}

}  // namespace eng
