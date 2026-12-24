// Библиотека поз и клипов («Удар правой», «Стойка», «Бег»): захват с персонажа, перенос на другого, зеркало влево-вправо.
#pragma once
#include <string>
#include <vector>

#include "scene.h"

namespace eng {

struct ActionKey {
    int frame = 0;          // от начала клипа
    Vec3 t;
    Quat r;
    int ease = 1;
    float bz[4] = {0.42f, 0.f, 0.58f, 1.f};
};
struct ActionBone {
    std::string name;       // кости сопоставляются по именам
    std::vector<ActionKey> keys;
};
struct ActionPreset {
    std::string name;
    bool clip = false;      // false - одна поза, true - движение
    int fps = 24;
    int len = 0;            // длина в кадрах (у позы 0)
    std::vector<ActionBone> bones;
    std::vector<ActionKey> root;   // перемещение всего персонажа относительно начала клипа
};

bool captureAction(Scene& sc, int objId, int frame, bool clip, ActionPreset& out, std::string& err);
ActionPreset mirrorAction(const Model& m, const ActionPreset& src);
bool applyAction(Scene& sc, int objId, int frame, const ActionPreset& preset, bool mirror, std::string& err);
std::string writeAction(const ActionPreset& a);
bool readAction(const std::string& text, ActionPreset& out);
std::string nextShotName(const std::string& name);   // Fight_01 -> Fight_02

}  // namespace eng
