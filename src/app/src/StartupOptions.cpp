#include <enginelab/app/StartupOptions.hpp>

#include <cstdint>
#include <cstdlib>
#include <stdexcept>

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
    if (value("--log-folder").isNotEmpty()) options.logFolder = file("--log-folder");
    options.probeCrash = value("--probe-crash");
    options.probeView = value("--probe-view");
    return options;
}

void crashForTest(const juce::String& kind) {
    if (kind == "access") {
        volatile std::uintptr_t nowhere = 8;
        *reinterpret_cast<volatile int*>(nowhere) = 1;
    }
    if (kind == "exception") throw std::runtime_error("asked for by a test");
    if (kind == "abort") std::abort();
}

} // namespace enginelab::ui
