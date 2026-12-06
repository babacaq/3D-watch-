#include "model.h"

#include <unordered_map>
#include <cstring>
#include <algorithm>

#include <cstddef>
#include <functional>

namespace eng {

void MeshData::upload() {
    if (vao || verts.empty()) return;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(verts.size() * sizeof(Vertex)), verts.data(), dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    glGenBuffers(1, &ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(indices.size() * sizeof(uint32_t)), indices.data(),
                 GL_STATIC_DRAW);
    const GLsizei stride = sizeof(Vertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Vertex, p));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Vertex, n));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void*)offsetof(Vertex, c));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Vertex, uv));
    glEnableVertexAttribArray(3);
    glVertexAttribIPointer(3, 4, GL_UNSIGNED_BYTE, stride, (const void*)offsetof(Vertex, j));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride, (const void*)offsetof(Vertex, w));
    glBindVertexArray(0);
}

void MeshData::updateVerts() {
    if (!vao || !vbo || verts.empty()) { stale = false; return; }
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(verts.size() * sizeof(Vertex)), verts.data(), GL_DYNAMIC_DRAW);
    stale = false;
}

void MeshData::release() {
    if (vao) glDeleteVertexArrays(1, &vao);
    if (vbo) glDeleteBuffers(1, &vbo);
    if (ibo) glDeleteBuffers(1, &ibo);
    vao = vbo = ibo = 0;
}

void MeshData::draw() const {
    if (!vao) return;
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, (GLsizei)indices.size(), GL_UNSIGNED_INT, nullptr);
}


// Если у меша все нормали «плоские» (у каждой вершины нормаль равна нормали своего треугольника), органические формы
// (голова, шар) выглядят гранёными. Сглаживаем нормали между соседними гранями, угол между которыми меньше порога;
// острые рёбра (кубики, руки-блоки) остаются резкими.
static void autoSmoothFlat(MeshData& m, float angleDeg) {
    size_t T = m.indices.size() / 3;
    if (T < 8 || m.verts.empty()) return;
    std::vector<Vec3> fn(T);
    for (size_t t = 0; t < T; t++) {
        uint32_t i0 = m.indices[t * 3], i1 = m.indices[t * 3 + 1], i2 = m.indices[t * 3 + 2];
        if (i0 >= m.verts.size() || i1 >= m.verts.size() || i2 >= m.verts.size()) return;
        Vec3 a(m.verts[i0].p[0], m.verts[i0].p[1], m.verts[i0].p[2]), b(m.verts[i1].p[0], m.verts[i1].p[1], m.verts[i1].p[2]), c(m.verts[i2].p[0], m.verts[i2].p[1], m.verts[i2].p[2]);
        fn[t] = cross(b - a, c - a);
    }
    // 1) все ли нормали плоские
    size_t flat = 0, nz = 0;
    for (size_t t = 0; t < T; t++) {
        float l = length(fn[t]);
        if (l < 1e-14f) continue;
        Vec3 u = fn[t] * (1.f / l);
        nz++;
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            const Vertex& v = m.verts[m.indices[t * 3 + k]];
            Vec3 n(v.n[0], v.n[1], v.n[2]);
            if (std::fabs(dot(n, u)) < 0.995f) { ok = false; break; }
        }
        if (ok) flat++;
    }
    if (nz < 8 || flat < nz * 98 / 100) return;
    // 2) группировка по положению
    struct Key { int x, y, z; bool operator==(const Key& o) const { return x == o.x && y == o.y && z == o.z; } };
    struct KH { size_t operator()(const Key& k) const { return ((size_t)(unsigned)k.x * 73856093u) ^ ((size_t)(unsigned)k.y * 19349663u) ^ ((size_t)(unsigned)k.z * 83492791u); } };
    auto key = [](const Vertex& v) { return Key{(int)std::lround(v.p[0] * 5000.f), (int)std::lround(v.p[1] * 5000.f), (int)std::lround(v.p[2] * 5000.f)}; };
    std::unordered_map<Key, std::vector<uint32_t>, KH> at;  // положение -> треугольники
    at.reserve(m.verts.size());
    for (size_t t = 0; t < T; t++)
        for (int k = 0; k < 3; k++) at[key(m.verts[m.indices[t * 3 + k]])].push_back((uint32_t)t);
    const float cosT = std::cos(angleDeg * 3.14159265f / 180.f);
    std::vector<Vertex> out = m.verts;
    for (size_t t = 0; t < T; t++) {
        float lt = length(fn[t]);
        if (lt < 1e-14f) continue;
        Vec3 ut = fn[t] * (1.f / lt);
        for (int k = 0; k < 3; k++) {
            uint32_t vi = m.indices[t * 3 + k];
            Vec3 sum;
            for (uint32_t o : at[key(m.verts[vi])]) {
                float lo = length(fn[o]);
                if (lo < 1e-14f) continue;
                if (dot(ut, fn[o] * (1.f / lo)) >= cosT) sum += fn[o];  // вес по площади
            }
            float l = length(sum);
            if (l > 1e-12f) { out[vi].n[0] = sum.x / l; out[vi].n[1] = sum.y / l; out[vi].n[2] = sum.z / l; }
        }
    }
    m.verts.swap(out);
}

void Model::finalize() {
    for (MeshData& mm : meshes) autoSmoothFlat(mm, 40.f);
    // Топологический порядок (родители раньше детей).
    order.clear();
    std::vector<char> done(nodes.size(), 0);
    std::function<void(int, int)> visit = [&](int i, int depth) {
        if (done[i] || depth > (int)nodes.size()) return;
        int p = nodes[i].parent;
        if (p >= 0 && p < (int)nodes.size()) visit(p, depth + 1);
        else nodes[i].parent = -1;
        if (!done[i]) { done[i] = 1; order.push_back(i); }
    };
    for (int i = 0; i < (int)nodes.size(); i++) visit(i, 0);

    // Мировые матрицы в bind-позе.
    std::vector<Mat4> world(nodes.size());
    for (int i : order) {
        Mat4 local = trs(nodes[i].t, nodes[i].r, nodes[i].s);
        world[i] = nodes[i].parent >= 0 ? world[nodes[i].parent] * local : local;
    }
    // Границы.
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    bool any = false;
    for (int i : order) {
        for (int mi : nodes[i].meshes) {
            const MeshData& m = meshes[mi];
            bool skinned = m.skin >= 0;
            for (const Vertex& v : m.verts) {
                Vec3 p{v.p[0], v.p[1], v.p[2]};
                if (!skinned) p = transformPoint(world[i], p);
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                any = true;
            }
        }
    }
    if (any) { bmin = lo; bmax = hi; }
}

void Texture::upload() {
    if (id || rgba.empty()) return;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    if (!video) glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, video ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, video ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, video ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    if (!video) {   // анизотропная фильтрация (расширение есть почти на всех GPU): текстуры под скользящим углом не мылятся
        static float maxAniso = -1.f;
        if (maxAniso < 0.f) {
            maxAniso = 0.f;
            const char* ext = (const char*)glGetString(GL_EXTENSIONS);
            glGetError();
            if (ext && std::strstr(ext, "GL_EXT_texture_filter_anisotropic")) {
                glGetFloatv(0x84FF /*GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT*/, &maxAniso);
                if (glGetError() != GL_NO_ERROR) maxAniso = 0.f;
            }
        }
        if (maxAniso > 1.f) glTexParameterf(GL_TEXTURE_2D, 0x84FE /*GL_TEXTURE_MAX_ANISOTROPY_EXT*/, std::min(8.f, maxAniso));
    }
    uploadedW_ = w; uploadedH_ = h;
}
void Texture::update() {
    if (!id || rgba.size() < (size_t)w * h * 4) return;
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (w != uploadedW_ || h != uploadedH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        uploadedW_ = w; uploadedH_ = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }
}
void Texture::release() {
    if (id) glDeleteTextures(1, &id);
    id = 0;
    uploadedW_ = uploadedH_ = 0;
}

void Model::upload() {
    for (auto& t : textures) t.upload();
    for (auto& m : meshes) m.upload();
    uploaded = true;
}
void Model::release() {
    for (auto& t : textures) t.release();
    for (auto& m : meshes) m.release();
    uploaded = false;
}
size_t Model::triangles() const {
    size_t n = 0;
    for (auto& m : meshes) n += m.triangles();
    return n;
}
size_t Model::jointCount() const {
    size_t n = 0;
    for (auto& s : skins) n += s.joints.size();
    return n;
}

}  // namespace eng
