// Формат Roblox: чтение .rbxm (бинарный) и .rbxmx (XML), запись .rbxm; сборка модели из частей.
// Здесь нет сцены и OpenGL-вызовов: экспорт сцены и перенос анимации лежат в rbxm_scene.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "math3d.h"
#include "model.h"

namespace eng {

// Номера типов свойств бинарного формата.
enum RbxType : uint8_t {
    RBX_STRING = 0x01, RBX_BOOL = 0x02, RBX_INT = 0x03, RBX_FLOAT = 0x04, RBX_DOUBLE = 0x05,
    RBX_COLOR3 = 0x0c, RBX_VECTOR3 = 0x0e, RBX_CFRAME = 0x10, RBX_TOKEN = 0x12, RBX_REF = 0x13, RBX_COLOR3UINT8 = 0x1a
};

// CFrame: положение и матрица поворота по строкам (R00, R01, R02, R10, ...), как в Roblox.
struct RbxCF {
    Vec3 p;
    float r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
};
RbxCF rbxCF(const Vec3& p, const Quat& q);
Quat rbxQuat(const RbxCF& c);

struct RbxValue {
    uint8_t type = 0;
    std::string s;
    double n = 0;      // bool, int, float, double, token; для ссылки - номер объекта (-1 = пусто)
    Vec3 v;            // Vector3 или цвет 0..1
    RbxCF cf;
    static RbxValue str(const std::string& x) { RbxValue a; a.type = RBX_STRING; a.s = x; return a; }
    static RbxValue boolean(bool x) { RbxValue a; a.type = RBX_BOOL; a.n = x ? 1 : 0; return a; }
    static RbxValue number(float x) { RbxValue a; a.type = RBX_FLOAT; a.n = x; return a; }
    static RbxValue token(int x) { RbxValue a; a.type = RBX_TOKEN; a.n = x; return a; }
    static RbxValue ref(int x) { RbxValue a; a.type = RBX_REF; a.n = x; return a; }
    static RbxValue vec(const Vec3& x) { RbxValue a; a.type = RBX_VECTOR3; a.v = x; return a; }
    static RbxValue color8(const Vec3& x) { RbxValue a; a.type = RBX_COLOR3UINT8; a.v = x; return a; }
    static RbxValue cframe(const RbxCF& x) { RbxValue a; a.type = RBX_CFRAME; a.cf = x; return a; }
};

struct RbxInst {
    std::string cls;
    int parent = -1;
    std::map<std::string, RbxValue> props;
    const RbxValue* get(const char* name) const {
        auto it = props.find(name);
        return it == props.end() ? nullptr : &it->second;
    }
    std::string name() const {
        const RbxValue* v = get("Name");
        return v ? v->s : cls;
    }
};

struct RbxDoc {
    std::vector<RbxInst> inst;
    int add(const std::string& cls, const std::string& name, int parent) {
        RbxInst i;
        i.cls = cls;
        i.parent = parent;
        i.props["Name"] = RbxValue::str(name);
        inst.push_back(std::move(i));
        return (int)inst.size() - 1;
    }
    std::vector<std::vector<int>> children() const;
    bool has(const char* cls) const {
        for (const auto& i : inst) if (i.cls == cls) return true;
        return false;
    }
};

// Распаковка блока LZ4 (без кадра). out должен уже иметь нужный размер; false - данные повреждены.
bool rbxLz4Decompress(const uint8_t* src, size_t n, std::vector<uint8_t>& out);

// .rbxm или .rbxmx (определяется по содержимому).
bool parseRbx(const uint8_t* data, size_t size, RbxDoc& doc, std::string* err);
// Бинарный .rbxm без сжатия.
std::vector<uint8_t> writeRbxm(const RbxDoc& doc);

bool rbxIsPart(const std::string& cls);
bool rbxHasParts(const RbxDoc& doc);
std::vector<int> rbxSequences(const RbxDoc& doc);  // номера объектов KeyframeSequence

// Модель из частей файла. Если части соединены Motor6D, получается персонаж с костями.
std::unique_ptr<Model> rbxToModel(const RbxDoc& doc, const std::string& name, std::string* err);

}  // namespace eng
