// Экспорт скелетной анимации в GLB (glTF 2.0) для игровых движков (Godot 4, Unity, Unreal): модель + скелет + запечённая анимация.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "scene.h"

namespace eng {

struct GlbOptions {
    int f0 = 1, f1 = 120;     // диапазон кадров
    int fps = 24;
    bool mesh = true;         // сетка, кожа, материалы и текстуры (иначе только скелет и анимация)
    bool rootMotion = true;   // узел Root с движением объекта по сцене; иначе модель в исходном масштабе на месте
    std::string animName = "PrismLab";
    bool gameClips = true;    // именованные клипы персонажа - отдельными анимациями, каждая с 0 с (диапазон f0..f1 тогда не нужен)
    std::string clipPrefix;   // приставка к именам анимаций (несколько персонажей в одном файле)
    const std::vector<GameClip>* clipsFrom = nullptr;  // клипы владельца: предмет со своим скелетом режется так же, как персонаж
    const std::vector<int>* onlyItems = nullptr;  // если задано: из предметов берутся только эти (при экспорте нескольких персонажей у предмета один владелец)
};

// Каждый кадр диапазона запекается из текущей сцены: клипы, ключи костей и рэгдолл. Ткань (вершинная) в glTF не попадает.
// Сцена временно перематывается и возвращается на прежний кадр.
bool exportSkeletalGlb(Scene& sc, int objectId, const GlbOptions& opt, std::vector<uint8_t>& out, std::string& err);

// Несколько персонажей (драка, толпа): у каждого свой скелет и клип, предметы достаются тому, у кого были в руках дольше всего;
// брошенные и переданные предметы запекаются в мировых координатах. Все персонажи собираются в один GLB.
// separate: вернуть отдельный файл на каждого (files[i].first - имя, files[i].second - GLB).
bool exportCharactersGlb(Scene& sc, const std::vector<int>& chars, const GlbOptions& opt, bool separate, std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string& err);

// Вся сцена одним файлом: все видимые объекты (и без скелета), прицепленные - в children хозяина, анимация "Scene".
bool exportSceneGlb(Scene& sc, const GlbOptions& opt, std::vector<uint8_t>& out, std::string& err);

// Предметы со своим скелетом (пистолет с затвором и магазином на костях), прицепленные к персонажу хотя бы на одном кадре диапазона.
// Такие предметы экспортируются отдельным скелетом со своей анимацией (положение в мире запечено), а не набором обычных деталей.
std::vector<int> rigItemsOf(Scene& sc, int charId, int f0, int f1);

// Склейка нескольких GLB в один (индексы узлов, мешей, материалов, текстур, скинов и анимаций сдвигаются).
bool mergeGlbs(const std::vector<std::vector<uint8_t>>& parts, const std::vector<std::string>& names, std::vector<uint8_t>& out, std::string& err,
               const std::vector<bool>* keepClipNames = nullptr);   // true: имена анимаций этой части оставить как есть

}  // namespace eng
