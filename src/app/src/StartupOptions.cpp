#include <enginelab/app/StartupOptions.hpp>

namespace enginelab::ui {

std::optional<StartupOptions> parseStartupOptions(const juce::StringArray& arguments) {
    const auto value = [&arguments](const char* option) {
        const auto index = arguments.indexOf(option);
        return index >= 0 && index + 1 < arguments.size() ? arguments[index + 1].unquoted() : juce::String();
    };
    const auto file = [&value](const char* option) {
        return juce::File::getCurrentWorkingDirectory().getChildFile(value(option));
    };
    if (value("--startup-report").isEmpty()) return std::nullopt;
    StartupOptions options;
    options.report = file("--startup-report");
    if (value("--recovery-folder").isNotEmpty()) options.recoveryFolder = file("--recovery-folder");
    if (value("--recovery-seconds").isNotEmpty())
        options.recoverySeconds = value("--recovery-seconds").getDoubleValue();
    options.probeEdit = arguments.contains("--probe-edit");
    options.recover = value("--recover") == "yes";
    return options;
}

} // namespace enginelab::ui
