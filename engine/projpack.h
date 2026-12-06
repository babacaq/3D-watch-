// Проект одним файлом (.prismpack = обычный ZIP): project.json + все модели, видео, звуки и картинки, на которые он ссылается.
// Такой файл можно сохранить в «Загрузки», перенести на другой телефон или сохранить на случай переустановки приложения.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace eng {

class Scene;

struct PackFile {
    std::string name;
    std::vector<uint8_t> data;
};

bool zipWrite(const std::vector<PackFile>& files, std::vector<uint8_t>& out);
bool zipRead(const std::vector<uint8_t>& zip, std::vector<PackFile>& out, std::string* err = nullptr);

// Собирает проект сцены в ZIP. Пути к файлам внутри project.json заменяются на метки, чтобы проект открывался в любом месте.
bool packProject(const Scene& scene, std::vector<uint8_t>& zipOut, std::string* err = nullptr);
// Распаковывает в destDir и возвращает project.json с настоящими путями. Имя проекта берётся из manifest.txt (может быть пустым).
bool unpackProject(const std::vector<uint8_t>& zip, const std::string& destDir, std::string& jsonOut, std::string& projectName, std::string* err = nullptr);

}  // namespace eng
