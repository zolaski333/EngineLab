#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace enginelab {

/** This build's version, `project(EngineLab VERSION ...)` ("0.16.0"). Every
    engine file it writes carries it as `enginelab_version`, for information:
    a reader never decides anything on it, the schema does that. */
[[nodiscard]] std::string_view engineLabVersion() noexcept;

/** Why an engine file of `schema` cannot be read here, naming the version
    that wrote it (`writtenBy`, empty when the file does not say) and the
    schemas this build reads. */
[[nodiscard]] std::string unsupportedEngineSchemaError(std::uint64_t schema, std::string_view writtenBy);

/** What a load tells the user about keys it did not read: who wrote the file,
    that their values are not in the engine and that a save writes them back, then
    one key per line. Empty when `keys` is. */
[[nodiscard]] std::string unknownEngineKeysNotice(std::string_view writtenBy, const std::vector<std::string>& keys);

} // namespace enginelab
