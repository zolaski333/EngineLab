#pragma once
#include <enginelab/foundation/EngineTypes.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace enginelab {
struct EngineDecodeResult final {
    EngineDecodeResult() = default;
    // Not an aggregate: `{ config, error }` stays the way to build one as
    // members are added (GCC's -Wmissing-field-initializers).
    EngineDecodeResult(std::optional<EngineConfig> decodedConfig, std::string decodeError = {})
        : config(std::move(decodedConfig)), error(std::move(decodeError)) {}

    std::optional<EngineConfig> config;
    std::string error;
    /** Keys the document holds that this version does not read, as paths
     *  ("engine.nitrous.boost_kw", "engine.cylinders[].swirl_ratio": `[]`
     *  stands for every element of an array), sorted, each once. Their values
     *  change nothing in the engine: `config.unreadSettings` keeps them, and
     *  a save writes them back. Set on a decoded engine;
     *  a document refused for another reason does not list them. */
    std::vector<std::string> unknownKeys;
    /** The EngineLab version the document says wrote it ("0.16.0"); empty
     *  when it does not say (every file before engine schema 10). */
    std::string writtenBy;
    [[nodiscard]] explicit operator bool() const noexcept { return config.has_value(); }
};
class IEngineSerializer {
public:
    virtual ~IEngineSerializer() = default;
    [[nodiscard]] virtual std::string encode(const EngineConfig&) const = 0;
    [[nodiscard]] virtual EngineDecodeResult decode(std::string_view document) const noexcept = 0;
};
} // namespace enginelab
