#include <enginelab/app/AppLog.hpp>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace enginelab {

AppLog::AppLog(juce::File folder) : folder_(std::move(folder)) {
    (void)folder_.createDirectory();
    const auto opened = folder_.getChildFile("last-start");
    const auto previous = opened.existsAsFile() ? opened.getLastModificationTime() : juce::Time();
    auto incidents = folder_.findChildFiles(juce::File::findFiles, false, "incident-*.txt");
    std::sort(incidents.begin(), incidents.end(), [](const juce::File& a, const juce::File& b) {
        return a.getFileName() > b.getFileName(); // the date is the name: newest first
    });
    if (!incidents.isEmpty() && incidents.getFirst().getLastModificationTime() >= previous)
        newIncident_ = incidents.getFirst();
    for (int index = keptIncidents; index < incidents.size(); ++index) (void)incidents[index].deleteFile();
    (void)opened.replaceWithText("The date of this file is the last time EngineLab started.\n");
}

void AppLog::rotate() const {
    if (file().getSize() < maximumBytes) return;
    (void)folder_.getChildFile("enginelab.1.log").moveFileTo(folder_.getChildFile("enginelab.2.log"));
    (void)file().moveFileTo(folder_.getChildFile("enginelab.1.log"));
}

void AppLog::write(const juce::String& line) {
    rotate();
    (void)file().appendText(juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S  ")
                                + withoutHome(line).replace("\r", "").trimEnd().replace("\n", "\n    ") + "\n",
                            false, false, "\n");
}

juce::String AppLog::withoutHome(const juce::String& text) {
    const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName();
    return home.length() > 3 ? text.replace(home, "~", true) : text;
}

namespace {
constexpr std::size_t engineNameBytes = 128;
std::array<char, engineNameBytes> incidentEngine {};
#if defined(_WIN32)
std::array<char, 32> incidentVersion {};
std::array<wchar_t, 1024> incidentFolder {};
ULONG_PTR programBase {};
ULONG_PTR programSize {};
volatile LONG incidentWritten {};

/** One report a process: a second error while writing the first ends here. */
void writeIncident(const char* what, unsigned long code, ULONG_PTR address, const CONTEXT& at) noexcept {
    if (InterlockedExchange(&incidentWritten, 1) != 0) return;
    SYSTEMTIME now {};
    GetLocalTime(&now);
    static std::array<wchar_t, 1200> path;
    if (swprintf_s(path.data(), path.size(), L"%s\\incident-%04u%02u%02u-%02u%02u%02u.txt", incidentFolder.data(),
                   now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond) < 0) return;
    const auto file = CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    static std::array<char, 8192> text;
    std::size_t length = 0;
    const auto add = [&length](const char* format, auto... values) {
        const auto written = _snprintf_s(text.data() + length, text.size() - length, _TRUNCATE, format, values...);
        length = written < 0 ? text.size() - 1 : length + static_cast<std::size_t>(written);
    };
    const auto place = [&add](ULONG_PTR where) {
        if (where >= programBase && where < programBase + programSize)
            add("  EngineLab.exe+0x%llX\r\n", static_cast<unsigned long long>(where - programBase));
        else
            add("  0x%llX (a system library)\r\n", static_cast<unsigned long long>(where));
    };
    add("EngineLab %s stopped on an error.\r\n%s\r\ncode 0x%08lX, thread %lu\r\nengine: %s\r\nat:\r\n",
        incidentVersion.data(), what, code, GetCurrentThreadId(), incidentEngine.data());
    place(address);
    // On disk before the walk below, which reads a stack that may be damaged.
    DWORD done {};
    (void)WriteFile(file, text.data(), static_cast<DWORD>(length), &done, nullptr);
    (void)FlushFileBuffers(file);
#if defined(_M_X64)
    length = 0;
    add("%s", "calls:\r\n");
    auto frame = at;
    for (int depth = 0; depth < 48 && frame.Rip != 0; ++depth) {
        place(static_cast<ULONG_PTR>(frame.Rip));
        DWORD64 base {};
        auto* function = RtlLookupFunctionEntry(frame.Rip, &base, nullptr);
        if (function == nullptr) {
            // A leaf function: its return address is on top of the stack.
            if (frame.Rsp == 0) break;
            frame.Rip = *reinterpret_cast<const DWORD64*>(frame.Rsp);
            frame.Rsp += 8;
            continue;
        }
        void* handler {};
        DWORD64 established {};
        (void)RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, frame.Rip, function, &frame, &handler, &established, nullptr);
    }
    (void)WriteFile(file, text.data(), static_cast<DWORD>(length), &done, nullptr);
#else
    (void)at;
#endif
    CloseHandle(file);
}

LONG WINAPI unhandledError(EXCEPTION_POINTERS* error) {
    constexpr DWORD cppException = 0xE06D7363;
    const auto code = error->ExceptionRecord->ExceptionCode;
    const auto* what = code == cppException ? "a C++ exception nobody caught"
        : code == EXCEPTION_ACCESS_VIOLATION ? "a memory access violation"
        : code == EXCEPTION_STACK_OVERFLOW ? "a stack overflow" : "a system error";
    writeIncident(what, code, reinterpret_cast<ULONG_PTR>(error->ExceptionRecord->ExceptionAddress),
                  *error->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH; // Windows ends the program as it would have
}

/** std::terminate on any thread ends in abort(), which the filter above does
    not see: it left 0xC0000409 and nothing else. */
void aborted(int) {
    CONTEXT here {};
    RtlCaptureContext(&here);
#if defined(_M_X64)
    writeIncident("the program gave up (std::terminate or abort)", 0xC0000409, static_cast<ULONG_PTR>(here.Rip), here);
#else
    writeIncident("the program gave up (std::terminate or abort)", 0xC0000409, 0, here);
#endif
}
#endif
} // namespace

void setIncidentEngine(const juce::String& name) noexcept {
    name.copyToUTF8(incidentEngine.data(), incidentEngine.size());
}

void installIncidentReport(const juce::File& folder, const juce::String& version) {
#if defined(_WIN32)
    (void)folder.createDirectory();
    version.copyToUTF8(incidentVersion.data(), incidentVersion.size());
    folder.getFullPathName().copyToUTF16(incidentFolder.data(), sizeof(incidentFolder));
    const auto module = reinterpret_cast<ULONG_PTR>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    const auto* header = reinterpret_cast<const IMAGE_NT_HEADERS*>(module + static_cast<ULONG_PTR>(dos->e_lfanew));
    programBase = module;
    programSize = header->OptionalHeader.SizeOfImage;
    // Room for the filter itself after a stack overflow of this thread.
    ULONG reserve = 32 * 1024;
    (void)SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(unhandledError);
    std::signal(SIGABRT, aborted);
#else
    juce::ignoreUnused(folder, version);
#endif
}

} // namespace enginelab
