#pragma once

#include <juce_core/juce_core.h>

namespace enginelab::ui {

/** Why this computer cannot run the 3-D view; empty when it can.
    Without a graphics driver (a virtual machine, some remote sessions, a card
    on Windows' basic driver) Windows still gives an OpenGL context, of version
    1.1. JUCE takes it, and the first call to a newer function jumps to address
    zero: the check has to come before the view is attached. Message thread.
    Elsewhere than on Windows it finds nothing to refuse.
    `withoutDriver` looks at Windows' own software OpenGL instead of the
    card's: what such a computer has, on one that has a driver. */
[[nodiscard]] juce::String graphicsShortfall(bool withoutDriver = false);

} // namespace enginelab::ui
