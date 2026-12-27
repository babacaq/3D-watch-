// Обмен со сценой: экспорт персонажа и сцены в .rbxm, перенос анимации Roblox на персонажа.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "rbxm.h"
#include "scene.h"

namespace eng {

constexpr int kRbxMaxFrames = 2000;  // длиннее анимация в файл не пишется

// Режим «Анимация персонажа»: KeyframeSequence -> Keyframe -> Pose. Кадры запекаются (IK, клипы, ключи, рэгдолл).
bool exportRbxAnimation(Scene& sc, int objId, int f0, int f1, int fps, bool loop, std::vector<uint8_t>& out, int* frames, std::string& err);
// Режим «Модель / Сцена»: видимые объекты как Part (коробки по габаритам) на кадре frame; прицепленные соединяются Motor6D.
bool exportRbxScene(Scene& sc, int frame, std::vector<uint8_t>& out, int* parts, std::string& err);
// KeyframeSequence номер seqInst -> ключи костей персонажа с кадра startFrame. Возвращает число ключевых кадров (0 - ошибка в err).
int applyRbxAnimation(Scene& sc, int objId, const RbxDoc& doc, int seqInst, int startFrame, std::string& err);

}  // namespace eng
