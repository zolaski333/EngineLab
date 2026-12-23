#include <enginelab/serialization/EngineFileVersion.hpp>

#include <enginelab/foundation/EngineTypes.hpp>

#ifndef ENGINELAB_VERSION
#error "ENGINELAB_VERSION must come from project(EngineLab VERSION ...)"
#endif

namespace enginelab {

std::string_view engineLabVersion() noexcept {
    return ENGINELAB_VERSION;
}

std::string unsupportedEngineSchemaError(std::uint64_t schema, std::string_view writtenBy) {
    const auto readable = "EngineLab " + std::string(engineLabVersion()) + " reads engine file schemas "
        + std::to_string(minimumSupportedEngineSchemaVersion) + " to " + std::to_string(currentEngineSchemaVersion);
    if (schema <= currentEngineSchemaVersion)
        return "Unsupported engine file schema " + std::to_string(schema) + ": " + readable + ".";
    const auto writer = writtenBy.empty() ? std::string("a newer EngineLab")
                                          : "EngineLab " + std::string(writtenBy);
    return "This engine was saved by " + writer + " (engine file schema " + std::to_string(schema) + "). "
        + readable + ": update EngineLab to open it.";
}

std::string unknownEngineKeysNotice(std::string_view writtenBy, const std::vector<std::string>& keys) {
    if (keys.empty()) return {};
    auto text = writtenBy.empty() ? std::string("The file holds")
                                  : "The file, saved by EngineLab " + std::string(writtenBy) + ", holds";
    text += keys.size() == 1 ? " a setting" : " " + std::to_string(keys.size()) + " settings";
    text += " this EngineLab (" + std::string(engineLabVersion()) + ") does not read: "
        + (keys.size() == 1 ? std::string("it is") : std::string("they are"))
        + " not in the engine, and saving it writes " + (keys.size() == 1 ? "it" : "them") + " back unchanged.";
    for (const auto& key : keys) text += "\n  " + key;
    return text;
}

} // namespace enginelab
