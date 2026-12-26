#include <enginelab/app/GraphicsProbe.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
#endif

namespace enginelab::ui {

#if defined(_WIN32)
namespace {
constexpr int neededMajor = 3;
constexpr int neededMinor = 2;

/** The version of the current context, "1.1.0" first in its text. */
[[nodiscard]] juce::String currentVersion() {
    const auto* text = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    return text != nullptr ? juce::String::fromUTF8(text) : juce::String();
}

[[nodiscard]] bool isEnough(const juce::String& version) {
    const auto major = version.getIntValue();
    const auto minor = version.fromFirstOccurrenceOf(".", false, false).getIntValue();
    return major > neededMajor || (major == neededMajor && minor >= neededMinor);
}

/** Windows' own software OpenGL among the window's pixel formats; 0: none. */
[[nodiscard]] int softwareFormat(HDC dc) {
    PIXELFORMATDESCRIPTOR format {};
    const auto count = DescribePixelFormat(dc, 1, sizeof(format), &format);
    for (int index = 1; index <= count; ++index) {
        if (DescribePixelFormat(dc, index, sizeof(format), &format) == 0) continue;
        constexpr DWORD wanted = PFD_SUPPORT_OPENGL | PFD_DRAW_TO_WINDOW | PFD_GENERIC_FORMAT;
        if ((format.dwFlags & wanted) == wanted && (format.dwFlags & PFD_GENERIC_ACCELERATED) == 0
            && format.iPixelType == PFD_TYPE_RGBA)
            return index;
    }
    return 0;
}

/** The newest of what the view would be given on this window: a 3.2 core
    context if the driver makes one, else the plain one. */
[[nodiscard]] juce::String offeredVersion(HDC dc, bool withoutDriver) {
    PIXELFORMATDESCRIPTOR wanted {};
    wanted.nSize = sizeof(wanted);
    wanted.nVersion = 1;
    wanted.dwFlags = PFD_SUPPORT_OPENGL | PFD_DRAW_TO_WINDOW | PFD_DOUBLEBUFFER;
    wanted.iPixelType = PFD_TYPE_RGBA;
    wanted.cColorBits = 24;
    wanted.cDepthBits = 16;
    const auto format = withoutDriver ? softwareFormat(dc) : ChoosePixelFormat(dc, &wanted);
    if (format == 0 || SetPixelFormat(dc, format, &wanted) == FALSE) return {};
    const auto plain = wglCreateContext(dc);
    if (plain == nullptr) return {};
    juce::String version;
    if (wglMakeCurrent(dc, plain) != FALSE) {
        version = currentVersion();
        if (!isEnough(version)) {
            using CreateContext = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
            // By way of void*: the two function types differ (C4191).
            const auto create = reinterpret_cast<CreateContext>(
                reinterpret_cast<void*>(wglGetProcAddress("wglCreateContextAttribsARB")));
            // WGL_CONTEXT_MAJOR_VERSION_ARB, _MINOR_VERSION_ARB, _PROFILE_MASK_ARB: core.
            constexpr int attributes[] { 0x2091, neededMajor, 0x2092, neededMinor, 0x9126, 1, 0 };
            if (const auto core = create != nullptr ? create(dc, nullptr, attributes) : nullptr) {
                if (wglMakeCurrent(dc, core) != FALSE) version = currentVersion();
                (void)wglMakeCurrent(nullptr, nullptr);
                (void)wglDeleteContext(core);
            }
        }
        (void)wglMakeCurrent(nullptr, nullptr);
    }
    (void)wglDeleteContext(plain);
    return version;
}
} // namespace

juce::String graphicsShortfall(bool withoutDriver) {
    const auto window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr,
                                        GetModuleHandleW(nullptr), nullptr);
    if (window == nullptr) return {}; // nothing learnt: the view's own checks remain
    const auto dc = GetDC(window);
    const auto version = dc != nullptr ? offeredVersion(dc, withoutDriver) : juce::String();
    if (dc != nullptr) (void)ReleaseDC(window, dc);
    (void)DestroyWindow(window);
    if (version.isEmpty()) return "no OpenGL on this computer";
    if (isEnough(version)) return {};
    return "OpenGL 3.2 needed, " + version.upToFirstOccurrenceOf(" ", false, false) + " found: no graphics driver?";
}
#else
juce::String graphicsShortfall(bool) { return {}; }
#endif

} // namespace enginelab::ui
