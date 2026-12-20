#include <enginelab/app/ListeningRoomSettings.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

namespace enginelab::ui {

juce::File ListeningRoomSettings::settingsFile() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("EngineLab").getChildFile("listening-room.json");
}

juce::String ListeningRoomSettings::toJson() const {
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty("enabled", enabled);
    object->setProperty("file", file);
    object->setProperty("wet_mix", static_cast<double>(wetMix));
    return juce::JSON::toString(juce::var(object.release()));
}

ListeningRoomSettings ListeningRoomSettings::fromJson(const juce::String& json) {
    ListeningRoomSettings settings;
    const auto parsed = juce::JSON::parse(json);
    const auto* object = parsed.getDynamicObject();
    if (object == nullptr) return settings;
    if (const auto& enabled = object->getProperty("enabled"); enabled.isBool())
        settings.enabled = static_cast<bool>(enabled);
    if (const auto& file = object->getProperty("file"); file.isString())
        settings.file = file.toString();
    if (const auto& mix = object->getProperty("wet_mix"); mix.isDouble() || mix.isInt()) {
        const auto value = static_cast<double>(mix);
        if (std::isfinite(value)) settings.wetMix = static_cast<float>(std::clamp(value, 0.0, 1.0));
    }
    // A room without a file cannot be on.
    if (settings.file.isEmpty()) settings.enabled = false;
    return settings;
}

void ListeningRoomSettings::load() {
    const auto target = settingsFile();
    *this = target.existsAsFile() ? fromJson(target.loadFileAsString()) : ListeningRoomSettings {};
}

void ListeningRoomSettings::save() const {
    const auto target = settingsFile();
    (void)target.getParentDirectory().createDirectory();
    (void)target.replaceWithText(toJson());
}

juce::String listeningRoomLabel(const ListeningRoomSettings& settings, bool loaded) {
    if (!settings.enabled || !loaded) return "Listening room: off";
    return "Listening room: " + juce::File(settings.file).getFileName() + ", "
        + juce::String(juce::roundToInt(settings.wetMix * 100.0F)) + " % wet";
}

} // namespace enginelab::ui
