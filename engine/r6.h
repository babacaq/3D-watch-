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
};
struct PoseClip {
    float fps = 15.f;
    std::vector<PoseFrame> frames;
};

// Файл .ppse (little-endian): "PPSE", u32 версия=1, u32 число кадров, u32 fps*1000, затем на кадр u32 valid и 33*4 float (x, y, z, видимость).
bool loadPoseFile(const std::string& path, PoseClip& out);
bool writePoseFile(const std::string& path, const PoseClip& clip);

// Индексы точек MediaPipe Pose.
enum PoseIdx { P_NOSE = 0, P_EAR_L = 7, P_EAR_R = 8, P_SH_L = 11, P_SH_R = 12, P_EL_L = 13, P_EL_R = 14, P_WR_L = 15, P_WR_R = 16,
               P_HIP_L = 23, P_HIP_R = 24, P_KN_L = 25, P_KN_R = 26, P_AN_L = 27, P_AN_R = 28 };

// Результат для одного кадра: повороты в пространстве родителя кости (поправка к позе покоя), высота корня.
struct R6Pose {
    Quat root, torso, head, armL, armR, legL, legR;
    float rootY = 0.f;                  // насколько поднять/опустить корень (метры персонажа)
    bool ok[7] = {false, false, false, false, false, false, false};  // корень, торс, голова, рука Л, рука П, нога Л, нога П
};

// Размеры встроенной R6: один «стад» = kR6Stud метров, рост 5 стад.
constexpr float kR6Stud = 0.3f;

// pose_world_landmarks -> повороты R6. Человек в кадре смотрит на камеру, персонаж смотрит вдоль +Z (как и камера по умолчанию в сцене).
// Рука и нога у R6 жёсткие: берётся среднее направление «плечо→локоть→запястье» (бедро→колено→щиколотка).
bool retargetPoseToR6(const PoseLandmark lm[kPoseLandmarks], R6Pose& out);

std::unique_ptr<Model> makeR6Model();

struct R6Bones {
    int root = -1, torso = -1, head = -1, armL = -1, armR = -1, legL = -1, legR = -1;
    bool ok() const { return torso >= 0 && head >= 0 && armL >= 0 && armR >= 0 && legL >= 0 && legR >= 0; }
};
// Ищет кости по именам (Torso, Head, Left Arm/LeftArm/ArmL ... без учёта регистра, пробелов и подчёркиваний).
R6Bones findR6Bones(const Model& m);

}  // namespace eng
