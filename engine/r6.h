// Персонаж типа Roblox R6 и перенос на него движений человека с видео.
// Видео разбирает MediaPipe PoseLandmarker (Java): для каждого кадра он отдаёт 33 точки pose_world_landmarks
// (метры, начало в центре таза, ось Y вниз). Здесь эти точки превращаются в повороты шести частей тела.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "math3d.h"
#include "model.h"

namespace eng {

constexpr int kPoseLandmarks = 33;
struct PoseLandmark { float x = 0, y = 0, z = 0, vis = 0; };
struct PoseFrame {
    PoseLandmark lm[kPoseLandmarks];
    bool valid = false;  // человек найден в этом кадре
    float cx = 0.5f, cy = 0.5f, h = 0.f;  // где человек в кадре видео (0..1) и его высота: по ним человека можно выбрать
};
struct PoseClip {
    float fps = 15.f;
    std::vector<PoseFrame> frames;
};
// Несколько людей в одном видео: дорожка на каждого (Java связывает людей между кадрами по положению).
struct PoseSet {
    float fps = 15.f;
    std::vector<std::vector<PoseFrame>> tracks;
    int count() const { return (int)tracks.size(); }
    PoseClip clip(int t) const;
    std::string describe(int t) const;  // "Человек 2: справа, крупно, виден в 87% кадров"
};

// Файл .ppse (little-endian): "PPS2", u32 версия=2, u32 кадров, u32 fps*1000, u32 дорожек; на кадр и дорожку:
// u32 valid, float cx, cy, h, 33*4 float (x, y, z, видимость). Старый "PPSE" (одна дорожка без cx/cy/h) тоже читается.
bool loadPoseFile(const std::string& path, PoseSet& out);
bool writePoseFile(const std::string& path, const PoseSet& set);
bool writePoseFile(const std::string& path, const PoseClip& clip);  // одна дорожка

// Индексы точек MediaPipe Pose.
enum PoseIdx { P_NOSE = 0, P_EAR_L = 7, P_EAR_R = 8, P_SH_L = 11, P_SH_R = 12, P_EL_L = 13, P_EL_R = 14, P_WR_L = 15, P_WR_R = 16,
               P_HIP_L = 23, P_HIP_R = 24, P_KN_L = 25, P_KN_R = 26, P_AN_L = 27, P_AN_R = 28 };

// Результат для одного кадра в системе персонажа (x - влево от него, y - вверх, z - вперёд), не зависит от костей конкретной модели.
// Углы костей модели считает Scene::applyPoseToR6 по позе покоя этой модели.
struct R6Pose {
    Quat yaw, chest, head;              // поворот корпуса вокруг вертикали, полная ориентация груди, ориентация головы
    Vec3 limb[4];                       // направления: рука Л, рука П, нога Л, нога П
    float rootY = 0.f;                  // подъём/опускание таза относительно позы покоя, доли длины ноги
    bool ok[7] = {false, false, false, false, false, false, false};  // yaw, грудь, голова, рука Л, рука П, нога Л, нога П
};

// Чистка точек перед переносом: исправляет «перескоки» левой и правой стороны, выбросы, закрывает короткие дыры
// и сглаживает дрожь фильтром One Euro (медленные движения - сильнее, быстрые - почти без задержки). follow 1 = без сглаживания.
PoseClip smoothPoseClip(const PoseClip& in, float follow);

// Размеры встроенной R6: один «стад» = kR6Stud метров, рост 5 стад.
constexpr float kR6Stud = 0.3f;

// pose_world_landmarks -> повороты R6. Человек в кадре смотрит на камеру, персонаж смотрит вдоль +Z (как и камера по умолчанию в сцене).
// Рука и нога у R6 жёсткие: берётся среднее направление «плечо→локоть→запястье» (бедро→колено→щиколотка).
bool retargetPoseToR6(const PoseLandmark lm[kPoseLandmarks], R6Pose& out);

std::unique_ptr<Model> makeR6Model();

struct R6Bones {
    int root = -1;   // самый верхний узел цепочки торса: получает поворот вокруг вертикали и подъём/приседание
    int torso = -1;  // Torso
    int chest = -1;  // кость, к которой прикреплены руки и голова (Waist, если есть, иначе Torso)
    int head = -1, armL = -1, armR = -1, legL = -1, legR = -1;
    bool ok() const { return torso >= 0 && chest >= 0 && head >= 0 && armL >= 0 && armR >= 0 && legL >= 0 && legR >= 0; }
};
// Ищет кости по именам (Torso, Waist, Head, Left Arm/LeftArm/ArmL ... без учёта регистра, пробелов и подчёркиваний).
// Подходит и встроенный R6, и модели Roblox/Prisma с такими костями; позы покоя могут быть любыми (развороты узлов на 180° и т.п.).
R6Bones findR6Bones(const Model& m);

}  // namespace eng
