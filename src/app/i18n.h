// Interface text: English in the code, translations looked up by that text.
#pragma once
#include <string>

namespace ll {
void SetLanguage(const std::string& lang);  // "pl" -> Polish, anything else English
const char* T(const char* english);
}  // namespace ll
