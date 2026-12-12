// Разрушение: разбиение поверхности модели на куски (ячейки Вороного по поверхности).
// Чисто геометрия, без OpenGL: можно тестировать без графики.
#pragma once
#include <cstdint>
#include <vector>

#include "math3d.h"

namespace eng {

struct FracVert { Vec3 p, n; float c[3] = {0.8f, 0.8f, 0.8f}; };
struct FracTri { FracVert v[3]; };

// Один кусок: треугольники в системе центра куска (по три вершины на треугольник).
struct FracChunk {
    Vec3 center;
    float area = 0.f;
    std::vector<FracVert> verts;
};

struct FractureOptions {
    int pieces = 24;          // сколько кусков получить (примерно)
    bool hasImpact = false;   // у точки удара куски мельче
    Vec3 impact;
    float focus = 0.7f;       // 0 - куски одинаковые, 1 - у удара намного мельче
    uint32_t seed = 1;
    int maxTris = 7000;       // до скольки треугольников дробим сетку, чтобы край куска не был «лесенкой»
    float variety = 0.35f;    // разброс размеров кусков 0..1
};

// Куски покрывают все исходные треугольники; сетка при необходимости измельчается.
std::vector<FracChunk> fractureTriangles(std::vector<FracTri> tris, const FractureOptions& o);

}  // namespace eng
