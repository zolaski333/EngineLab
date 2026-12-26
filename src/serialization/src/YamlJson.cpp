#include <enginelab/serialization/YamlJson.hpp>

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace enginelab {
using Json = nlohmann::json;

void emitYaml(YAML::Emitter& out, const Json& value) {
    if (value.is_object()) {
        out << YAML::BeginMap;
        for (const auto& [key, item] : value.items()) {
            out << YAML::Key << key << YAML::Value;
            emitYaml(out, item);
        }
        out << YAML::EndMap;
    } else if (value.is_array()) {
        // A row of numbers on one line keeps a table readable.
        if (std::all_of(value.begin(), value.end(), [](const Json& item) { return item.is_primitive(); }))
            out << YAML::Flow;
        out << YAML::BeginSeq;
        for (const auto& item : value) emitYaml(out, item);
        out << YAML::EndSeq;
    } else if (value.is_string()) {
        out << YAML::DoubleQuoted << value.get<std::string>();
    } else if (value.is_null()) {
        out << YAML::Null;
    } else {
        out << value.dump();
    }
}

namespace {
/** How far jsonOf() goes into a YAML tree. An alias may point back at its
    own sequence (`&loop [*loop]`): the tree never ends, and the recursion ran
    the stack out and ended the process (audit PG-07). Aliases repeated level
    after level grow as a power instead. The tables nest four deep and hold
    a few thousand values. */
struct JsonOfBudget final {
    static constexpr std::size_t maximumDepth { 64 };
    std::size_t nodesLeft { 1'000'000 };
};

[[nodiscard]] Json jsonOf(const YAML::Node& node, JsonOfBudget& budget, std::size_t depth) {
    if (depth > JsonOfBudget::maximumDepth) throw std::runtime_error("the file nests too deep (an alias loop?)");
    if (budget.nodesLeft == 0) throw std::runtime_error("the file holds too many values (repeated aliases?)");
    --budget.nodesLeft;
    switch (node.Type()) {
    case YAML::NodeType::Map: {
        auto object = Json::object();
        for (const auto& item : node)
            object[item.first.as<std::string>()] = jsonOf(item.second, budget, depth + 1);
        return object;
    }
    case YAML::NodeType::Sequence: {
        auto array = Json::array();
        for (const auto& item : node) array.push_back(jsonOf(item, budget, depth + 1));
        return array;
    }
    case YAML::NodeType::Scalar: {
        const auto& text = node.Scalar();
        // A quoted scalar is a string whatever it holds.
        if (node.Tag() == "!") return text;
        if (text == "true") return true;
        if (text == "false") return false;
        if (text == "~" || text == "null") return nullptr;
        auto number = Json::parse(text, nullptr, false);
        if (!number.is_discarded() && number.is_number()) return number;
        return text;
    }
    default:
        return nullptr;
    }
}

} // namespace

Json jsonOf(const YAML::Node& node) {
    JsonOfBudget budget;
    return jsonOf(node, budget, 0);
}

} // namespace enginelab
