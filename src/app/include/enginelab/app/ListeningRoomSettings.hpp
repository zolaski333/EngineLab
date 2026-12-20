#pragma once

#include <juce_core/juce_core.h>

namespace enginelab::ui {

/** The listening room as the user left it (ListeningRoom): saved in
    listening-room.json beside units.json, restored at start-up. Off by default,
    and with no file: EngineLab ships no impulse response. */
struct ListeningRoomSettings final {
    bool enabled { false };
    /** The user's impulse response, an absolute path; kept when it fails to
        load (a drive not plugged in), so the next start can find it. */
    juce::String file {};
    /** 0 = dry only, 1 = the room only. */
    float wetMix { 1.0F };

    /** The mixes the menu offers. */
    static constexpr float mixChoices[] { 0.25F, 0.50F, 0.75F, 1.0F };

    [[nodiscard]] static juce::File settingsFile();
    [[nodiscard]] juce::String toJson() const;
    /** Unknown or invalid values keep their defaults. */
    [[nodiscard]] static ListeningRoomSettings fromJson(const juce::String& json);
    void load();
    void save() const;

    bool operator==(const ListeningRoomSettings&) const = default;
};

/** The menu's label: "Listening room: off", or the room's file name with its
    mix ("Listening room: hall.wav, 50 % wet"). `loaded` is false when the file
    failed to load: the room is then off whatever `enabled` says. */
[[nodiscard]] juce::String listeningRoomLabel(const ListeningRoomSettings&, bool loaded);

} // namespace enginelab::ui
