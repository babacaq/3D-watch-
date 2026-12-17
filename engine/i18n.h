#pragma once
// Язык интерфейса. Тексты в коде написаны по-русски; при включённом английском tr() подставляет перевод из
// engine/i18n_en.inc (его собирает tools/gen_i18n.py из tools/i18n/en_*.py). Не нашли перевод - остаётся русский.
#include <string>

namespace eng {

enum class Lang { RU = 0, EN = 1 };

void setLang(Lang l);
Lang lang();

// Перевод строки. Возвращает ссылку: либо на саму s, либо на запись кэша (годится до следующего вызова tr).
const std::string& tr(const std::string& s);

bool hasCyrillic(const std::string& s);

// Для тестов: сколько записей в словаре
int i18nEntries();

}  // namespace eng
