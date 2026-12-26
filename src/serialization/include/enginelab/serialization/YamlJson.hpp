#pragma once
#include <nlohmann/json.hpp>
#include <yaml-cpp/yaml.h>

namespace enginelab {

/** A JSON tree in YAML: strings quoted, numbers as JSON writes them (the
    shortest text that reads back to the same double), so jsonOf() gives the
    same tree back. */
void emitYaml(YAML::Emitter& out, const nlohmann::json& value);

/** A YAML tree as JSON. Throws std::runtime_error on an alias loop. */
[[nodiscard]] nlohmann::json jsonOf(const YAML::Node& node);

} // namespace enginelab
