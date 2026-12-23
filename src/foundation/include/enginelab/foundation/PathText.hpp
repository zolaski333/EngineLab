#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace enginelab {

/** A path as UTF-8 text, for a message, a JSON field or a key.
 *
 *  `path::string()` converts to the active code page on Windows (1252 in
 *  western Europe): it throws on a character outside that page, which ended
 *  the program at start-up from a folder named in Greek or Polish (audit
 *  LOG-01), and what it does convert is not the UTF-8 the rest of the program
 *  reads. The EngineLab.PathConversions test keeps it out of `src/`. */
[[nodiscard]] inline std::string pathText(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

/** The path UTF-8 text names. A `path` built from a narrow string reads it in
 *  the active code page on Windows. */
[[nodiscard]] inline std::filesystem::path pathFromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

} // namespace enginelab
