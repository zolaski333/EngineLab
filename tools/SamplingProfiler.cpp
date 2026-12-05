// Sampling profiler for Windows, without administrator rights.
//
//   EngineLabSamplingProfiler [--warmup s] [--seconds s] [--interval-ms ms]
//                             [--top n] [--main-thread] [--running]
//                             -- <program> [arguments...]
//
// Starts the program, waits `--warmup`, then every `--interval-ms` suspends
// each of its threads, walks its stack and resumes it. A sample counts only
// for a thread that used CPU since the previous one, weighted by that CPU
// time, so a parked thread costs nothing and a spinning one costs what it
// burns. Prints the self and the inclusive share of CPU per function, and per
// thread.
//
// A light thread that runs in short bursts (the message thread) is misread by
// that weighting: its CPU is charged in 15.6 ms ticks, and whatever it ran
// after the last sample of a burst is charged to the wait it sits in at the
// next. `--running` samples it in time instead: each sample weighs the wall
// time since the thread's previous one, and a sample whose innermost frame is
// a wait (GetMessage, Wait..., DelayExecution) counts for nothing, so the
// shares are of the time the thread ran or was ready to. `--main-thread`
// samples only the program's first thread (a JUCE application's message
// thread), so the interval stays near `--interval-ms`. The program must carry
// a PDB: build it in a tree whose Release flags add /Zi and whose linker adds
// /DEBUG (docs/tests-and-validation.md).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

struct ThreadSampler final {
    HANDLE handle { nullptr };
    double lastCpuSeconds { 0.0 };
    double cpuSeconds { 0.0 };
};

std::uint64_t threadCpu100ns(HANDLE thread) {
    FILETIME created {}, exited {}, kernel {}, user {};
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) return 0;
    const auto join = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
    };
    return join(kernel) + join(user);
}

std::string symbolName(HANDLE process, DWORD64 address) {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 511;
    DWORD64 displacement = 0;
    if (SymFromAddr(process, address, &displacement, symbol)) {
        std::string name(symbol->Name);
        // A lambda's name is only its ordinal in the enclosing function: add
        // the source line it starts on, so `step`'s many lambdas can be told
        // apart.
        IMAGEHLP_LINE64 line {};
        line.SizeOfStruct = sizeof(line);
        DWORD lineDisplacement = 0;
        if (name.find("lambda") != std::string::npos
            && SymGetLineFromAddr64(process, symbol->Address, &lineDisplacement, &line))
            name += " (line " + std::to_string(line.LineNumber) + ")";
        return name;
    }
    IMAGEHLP_MODULE64 module {};
    module.SizeOfStruct = sizeof(module);
    if (SymGetModuleInfo64(process, address, &module)) return std::string(module.ModuleName) + "!?";
    return "?";
}

std::string quoteArgument(const std::string& argument) {
    if (!argument.empty() && argument.find_first_of(" \t\"") == std::string::npos) return argument;
    std::string quoted = "\"";
    for (const auto character : argument) {
        if (character == '"') quoted += '\\';
        quoted += character;
    }
    return quoted + "\"";
}

}  // namespace

int main(int argc, char** argv) {
    double warmupSeconds = 3.0;
    double sampleSeconds = 10.0;
    int intervalMs = 2;
    std::size_t top = 40;
    auto mainThreadOnly = false;
    auto running = false;
    int programIndex = -1;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--") { programIndex = index + 1; break; }
        if (argument == "--main-thread") { mainThreadOnly = true; continue; }
        if (argument == "--running") { running = true; continue; }
        if (index + 1 >= argc) break;
        if (argument == "--warmup") warmupSeconds = std::stod(argv[++index]);
        else if (argument == "--seconds") sampleSeconds = std::stod(argv[++index]);
        else if (argument == "--interval-ms") intervalMs = std::max(1, std::stoi(argv[++index]));
        else if (argument == "--top") top = static_cast<std::size_t>(std::stoul(argv[++index]));
    }
    if (programIndex < 0 || programIndex >= argc) {
        std::cerr << "usage: EngineLabSamplingProfiler [--warmup s] [--seconds s] [--interval-ms ms]"
                     " [--top n] [--main-thread] [--running] -- <program> [arguments...]\n";
        return EXIT_FAILURE;
    }
    // What a sample weighs: the thread's CPU time, or with --running the wall
    // time since its previous sample.
    const auto cpuSeconds = [running](HANDLE thread) {
        if (running)
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        return static_cast<double>(threadCpu100ns(thread)) * 1.0e-7;
    };
    std::string commandLine;
    for (int index = programIndex; index < argc; ++index)
        commandLine += (commandLine.empty() ? "" : " ") + quoteArgument(argv[index]);

    STARTUPINFOA startup {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child {};
    std::vector<char> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back('\0');
    if (!CreateProcessA(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
            &startup, &child)) {
        std::cerr << "cannot start: " << commandLine << " (error " << GetLastError() << ")\n";
        return EXIT_FAILURE;
    }
    std::this_thread::sleep_for(std::chrono::duration<double>(warmupSeconds));
    if (WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) {
        std::cerr << "the program ended during the warm-up\n";
        return EXIT_FAILURE;
    }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    if (!SymInitialize(child.hProcess, nullptr, TRUE)) {
        std::cerr << "SymInitialize failed (error " << GetLastError() << ")\n";
        return EXIT_FAILURE;
    }

    std::map<DWORD, ThreadSampler> threads;
    std::unordered_map<DWORD64, double> selfSeconds;
    std::unordered_map<DWORD64, double> inclusiveSeconds;
    std::map<DWORD, std::map<DWORD64, double>> threadTopFrames;
    std::map<DWORD, std::map<DWORD64, double>> threadInclusive;
    std::map<std::pair<DWORD64, DWORD64>, double> selfByCaller;
    // The serial term: samples of a thread running EngineSimulator::step that
    // are not inside a CylinderWorkerPool call -- the time the workers wait
    // on. Self per function, and inclusive per source line of `step` itself
    // (its outermost frame there), so a 4,000-line function can be read.
    std::unordered_map<DWORD64, std::string> functionNames;
    std::unordered_map<DWORD64, DWORD> addressLines;
    std::unordered_map<DWORD64, double> serialSelf;
    std::map<DWORD, double> serialStepLines;
    double serialSeconds = 0.0;
    double stepSeconds = 0.0;
    const auto nameOf = [&](DWORD64 function) -> const std::string& {
        auto found = functionNames.find(function);
        if (found == functionNames.end())
            found = functionNames.emplace(function, symbolName(child.hProcess, function)).first;
        return found->second;
    };
    const auto lineOf = [&](DWORD64 address) {
        auto found = addressLines.find(address);
        if (found != addressLines.end()) return found->second;
        IMAGEHLP_LINE64 line {};
        line.SizeOfStruct = sizeof(line);
        DWORD displacement = 0;
        const DWORD number = SymGetLineFromAddr64(child.hProcess, address, &displacement, &line)
            ? line.LineNumber : 0;
        addressLines.emplace(address, number);
        return number;
    };
    double totalSeconds = 0.0;
    timeBeginPeriod(1);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(sampleSeconds);
    std::size_t round = 0;
    while (std::chrono::steady_clock::now() < end
           && WaitForSingleObject(child.hProcess, 0) != WAIT_OBJECT_0) {
        if (round++ % 50 == 0) {
            const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 entry {};
            entry.dwSize = sizeof(entry);
            for (auto more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
                if (entry.th32OwnerProcessID != child.dwProcessId || threads.contains(entry.th32ThreadID)) continue;
                if (mainThreadOnly && entry.th32ThreadID != child.dwThreadId) continue;
                const auto handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                    FALSE, entry.th32ThreadID);
                if (handle) threads[entry.th32ThreadID] = { handle, cpuSeconds(handle), 0.0 };
            }
            CloseHandle(snapshot);
        }
        for (auto& [id, thread] : threads) {
            const auto cpu = cpuSeconds(thread.handle);
            const auto used = std::max(0.0, cpu - thread.lastCpuSeconds);
            thread.lastCpuSeconds = cpu;
            if (used <= 0.0) continue;
            if (SuspendThread(thread.handle) == static_cast<DWORD>(-1)) continue;
            CONTEXT context {};
            context.ContextFlags = CONTEXT_FULL;
            std::vector<DWORD64> frames;
            if (GetThreadContext(thread.handle, &context)) {
                STACKFRAME64 frame {};
                frame.AddrPC.Offset = context.Rip;
                frame.AddrPC.Mode = AddrModeFlat;
                frame.AddrFrame.Offset = context.Rbp;
                frame.AddrFrame.Mode = AddrModeFlat;
                frame.AddrStack.Offset = context.Rsp;
                frame.AddrStack.Mode = AddrModeFlat;
                while (frames.size() < 96
                       && StackWalk64(IMAGE_FILE_MACHINE_AMD64, child.hProcess, thread.handle, &frame, &context,
                              nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)
                       && frame.AddrPC.Offset != 0)
                    frames.push_back(frame.AddrPC.Offset);
            }
            ResumeThread(thread.handle);
            if (frames.empty()) continue;
            // Functions, not addresses: an address maps to its symbol's start.
            std::vector<DWORD64> functions;
            for (const auto address : frames) {
                DWORD64 displacement = 0;
                alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 8] {};
                auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
                symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
                symbol->MaxNameLen = 1;
                functions.push_back(SymFromAddr(child.hProcess, address, &displacement, symbol)
                    ? symbol->Address : address);
            }
            if (running) {
                const auto& innermost = nameOf(functions.front());
                if (innermost.find("Wait") != std::string::npos || innermost.find("GetMessage") != std::string::npos
                    || innermost.find("DelayExecution") != std::string::npos)
                    continue;
            }
            thread.cpuSeconds += used;
            totalSeconds += used;
            selfSeconds[functions.front()] += used;
            threadTopFrames[id][functions.front()] += used;
            const auto caller = std::find_if(functions.begin(), functions.end(),
                [&](DWORD64 function) { return function != functions.front(); });
            selfByCaller[{ functions.front(), caller == functions.end() ? 0 : *caller }] += used;
            {
                auto inPool = false;
                std::size_t outermostStep = functions.size();
                for (std::size_t index = 0; index < functions.size(); ++index) {
                    const auto& name = nameOf(functions[index]);
                    if (name.find("CylinderWorkerPool::") != std::string::npos) inPool = true;
                    if (name == "enginelab::EngineSimulator::step") outermostStep = index;
                }
                if (outermostStep < functions.size()) {
                    stepSeconds += used;
                    if (!inPool) {
                        serialSeconds += used;
                        serialSelf[functions.front()] += used;
                        serialStepLines[lineOf(frames[outermostStep])] += used;
                    }
                }
            }
            std::set<DWORD64> seen;
            for (const auto function : functions)
                if (seen.insert(function).second) {
                    inclusiveSeconds[function] += used;
                    threadInclusive[id][function] += used;
                }
        }
        Sleep(static_cast<DWORD>(intervalMs));
    }
    timeEndPeriod(1);

    const auto print = [&](const char* title, const std::unordered_map<DWORD64, double>& table) {
        std::vector<std::pair<double, DWORD64>> rows;
        for (const auto& [address, seconds] : table) rows.emplace_back(seconds, address);
        std::sort(rows.rbegin(), rows.rend());
        std::printf("\n%s (%% of %.2f CPU-s sampled)\n", title, totalSeconds);
        for (std::size_t index = 0; index < std::min(top, rows.size()); ++index)
            std::printf("%6.2f %%  %s\n", 100.0 * rows[index].first / std::max(1.0e-12, totalSeconds),
                symbolName(child.hProcess, rows[index].second).c_str());
    };
    print("self", selfSeconds);
    print("inclusive", inclusiveSeconds);
    std::printf("\nthreads\n");
    for (const auto& [id, thread] : threads) {
        if (thread.cpuSeconds <= 0.0) continue;
        DWORD64 hottest = 0;
        double hottestSeconds = 0.0;
        for (const auto& [address, seconds] : threadTopFrames[id])
            if (seconds > hottestSeconds) { hottest = address; hottestSeconds = seconds; }
        std::printf("%6lu %6.2f %% CPU-s %.2f, hottest %s\n", id, 100.0 * thread.cpuSeconds / std::max(1.0e-12, totalSeconds),
            thread.cpuSeconds, symbolName(child.hProcess, hottest).c_str());
    }
    std::printf("\nself by caller\n");
    {
        std::vector<std::pair<double, std::pair<DWORD64, DWORD64>>> rows;
        for (const auto& [pair, seconds] : selfByCaller) rows.emplace_back(seconds, pair);
        std::sort(rows.rbegin(), rows.rend());
        for (std::size_t index = 0; index < std::min(top, rows.size()); ++index)
            std::printf("%6.2f %%  %s  <-  %s\n", 100.0 * rows[index].first / std::max(1.0e-12, totalSeconds),
                symbolName(child.hProcess, rows[index].second.first).c_str(),
                symbolName(child.hProcess, rows[index].second.second).c_str());
    }
    for (const auto& [id, frames] : threadTopFrames) {
        std::vector<std::pair<double, DWORD64>> rows;
        for (const auto& [address, seconds] : frames) rows.emplace_back(seconds, address);
        std::sort(rows.rbegin(), rows.rend());
        std::printf("\nthread %lu self\n", id);
        for (std::size_t index = 0; index < std::min<std::size_t>(15, rows.size()); ++index)
            std::printf("%6.2f %%  %s\n", 100.0 * rows[index].first / std::max(1.0e-12, threads[id].cpuSeconds),
                symbolName(child.hProcess, rows[index].second).c_str());
    }
    // Per thread, inclusive: what a saturated master spends outside the
    // dispatches is the serial term the workers wait on.
    for (const auto& [id, functions] : threadInclusive) {
        if (threads[id].cpuSeconds <= 0.0) continue;
        std::vector<std::pair<double, DWORD64>> rows;
        for (const auto& [address, seconds] : functions) rows.emplace_back(seconds, address);
        std::sort(rows.rbegin(), rows.rend());
        std::printf("\nthread %lu inclusive\n", id);
        for (std::size_t index = 0; index < std::min(top, rows.size()); ++index)
            std::printf("%6.2f %%  %s\n", 100.0 * rows[index].first / std::max(1.0e-12, threads[id].cpuSeconds),
                symbolName(child.hProcess, rows[index].second).c_str());
    }
    std::printf("\nserial (outside CylinderWorkerPool, inside EngineSimulator::step): "
                "%.2f of %.2f CPU-s in step\n", serialSeconds, stepSeconds);
    {
        std::vector<std::pair<double, DWORD64>> rows;
        for (const auto& [address, seconds] : serialSelf) rows.emplace_back(seconds, address);
        std::sort(rows.rbegin(), rows.rend());
        for (std::size_t index = 0; index < std::min(top, rows.size()); ++index)
            std::printf("%6.2f %%  %s\n", 100.0 * rows[index].first / std::max(1.0e-12, serialSeconds),
                nameOf(rows[index].second).c_str());
        std::vector<std::pair<double, DWORD>> lines;
        for (const auto& [line, seconds] : serialStepLines) lines.emplace_back(seconds, line);
        std::sort(lines.rbegin(), lines.rend());
        std::printf("\nserial by line of EngineSimulator::step (inclusive)\n");
        for (std::size_t index = 0; index < std::min(top, lines.size()); ++index)
            std::printf("%6.2f %%  line %lu\n", 100.0 * lines[index].first / std::max(1.0e-12, serialSeconds),
                lines[index].second);
    }
    SymCleanup(child.hProcess);
    TerminateProcess(child.hProcess, 0);
    for (auto& [id, thread] : threads) CloseHandle(thread.handle);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return EXIT_SUCCESS;
}
