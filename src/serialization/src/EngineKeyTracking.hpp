#pragma once
// Private to EngineLabSerialization: which keys of an engine document the
// decoder reads, so a load can name the ones it does not (a newer version's
// settings, a typo, a retired key) instead of dropping them in silence.

#include <enginelab/foundation/EngineTypes.hpp>

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace enginelab::detail {

/**
 * nlohmann's object type, remembering every key looked up in it. On a const
 * tree, value(), contains(), at(), find() and operator[] all go through the
 * map's find() (count() through count()), so after a decode the keys never
 * asked for are exactly the ones the decoder does not read. A key asked for
 * and absent is remembered too: it is part of what this version reads.
 */
template <class Key, class Value, class Compare = std::less<Key>,
          class Allocator = std::allocator<std::pair<const Key, Value>>>
class KeyRequestMap : public std::map<Key, Value, Compare, Allocator> {
    using Base = std::map<Key, Value, Compare, Allocator>;

public:
    using Base::Base;

    template <class K>
    [[nodiscard]] typename Base::iterator find(const K& key) {
        note(key);
        return Base::find(key);
    }
    template <class K>
    [[nodiscard]] typename Base::const_iterator find(const K& key) const {
        note(key);
        return Base::find(key);
    }
    template <class K>
    [[nodiscard]] typename Base::size_type count(const K& key) const {
        note(key);
        return Base::count(key);
    }

    [[nodiscard]] bool requested(std::string_view key) const { return requested_.find(key) != requested_.end(); }
    [[nodiscard]] const std::set<std::string, std::less<>>& requestedKeys() const noexcept { return requested_; }

private:
    template <class K>
    void note(const K& key) const {
        const std::string_view name(key);
        if (requested_.find(name) == requested_.end()) requested_.emplace(name);
    }

    mutable std::set<std::string, std::less<>> requested_;
};

/** The engine documents' JSON tree: nlohmann's, with KeyRequestMap objects.
    Its text, key order included, is nlohmann::json's. */
using TrackedJson = nlohmann::basic_json<KeyRequestMap>;

/** The keys the JSON decoder asks of each object of an engine document, by
    the object's path: "" for the document, "engine", "engine.cylinders[]"
    (`[]` for every element of an array). */
using KeyVocabulary = std::map<std::string, std::set<std::string, std::less<>>, std::less<>>;

/** The ECU tables of a saved engine, at the document's root: SavedEngines
    reads and writes them, so they are never kept as an unread setting. */
inline constexpr std::string_view calibrationTablesKey = "ecu_calibration";

/** `parent.key`, or `key` at the document's root. */
[[nodiscard]] inline std::string keyPath(std::string_view parent, std::string_view key) {
    if (parent.empty()) return std::string(key);
    std::string path;
    path.reserve(parent.size() + 1 + key.size());
    path.append(parent).append(1, '.').append(key);
    return path;
}

/**
 * What the JSON decoder reads of an engine document holding `config`: the
 * document the JSON encoder writes for it, decoded, and the keys asked of
 * each of its objects. A YAML document shares the JSON one's keys and shape,
 * so its keys outside this vocabulary are the ones neither decoder reads.
 * Empty if that round trip fails (the catalogue round-trip tests keep it
 * from failing).
 */
[[nodiscard]] KeyVocabulary engineKeyVocabulary(const EngineConfig& config);

} // namespace enginelab::detail
