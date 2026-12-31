// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "core/bitboard.hpp"
#include "core/zobrist.hpp"
#include "eval/eval.hpp"
#include "eval/nnue.hpp"
#include "uci/uci.hpp"
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

// For finding the running executable. Included after the engine headers, so that the macros of windows.h cannot clash
// with names in the engine.
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#  include <cstdint>
#endif

namespace {

namespace fs = std::filesystem;

// Folder of the running executable (not the current directory)
fs::path executable_dir(const char* argv0) {
    std::error_code ec;
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        buf.resize(n);
        return fs::path(buf).parent_path();
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (size > 0 && _NSGetExecutablePath(buf.data(), &size) == 0) {
        fs::path p = fs::weakly_canonical(fs::path(buf.c_str()), ec);
        if (!ec) return p.parent_path();
    }
#else
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
    ec.clear();
#endif
    if (argv0 && *argv0) {
        fs::path p = fs::absolute(fs::path(argv0), ec);
        if (!ec) return p.parent_path();
    }
    return {};
}

// Loads the default network "rsengine.rsnnue". It is looked for next to the executable, then in the resource folder
// of an installed app (macOS: Contents/MacOS -> ../Resources, Linux: /usr/bin -> ../lib/rsBase), then in the current
// directory. Returns the path, or an empty string when the built-in weights stay active.
std::string load_default_network(const char* argv0) {
    const char* kName = "rsengine.rsnnue";
    std::vector<fs::path> candidates;
    fs::path dir = executable_dir(argv0);
    if (!dir.empty()) {
        candidates.push_back(dir / kName);
#if defined(__APPLE__)
        candidates.push_back(dir.parent_path() / "Resources" / kName);
#elif !defined(_WIN32)
        candidates.push_back(dir.parent_path() / "lib" / "rsBase" / kName);
        candidates.push_back(dir.parent_path() / "lib" / "rsbase" / kName);
#endif
    }
    candidates.push_back(fs::path(kName));
    for (const fs::path& p : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) continue;
        if (!rs::NNUE::global_network().load(p)) continue;
        const auto s = p.u8string();
        return std::string(s.begin(), s.end());
    }
    return {};
}

// A portable build (make ARCH=...) uses instructions that the CPU must support. Check this before anything else runs,
// so that an unsupported CPU gives a clear message and not a crash.
const char* missing_cpu_feature() {
#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
    __builtin_cpu_init();
#  if defined(__AVX512BW__)
    if (!__builtin_cpu_supports("avx512f") || !__builtin_cpu_supports("avx512bw")) return "AVX-512";
#  endif
#  if defined(__AVX2__)
    if (!__builtin_cpu_supports("avx2")) return "AVX2";
#  endif
#  if defined(__FMA__)
    if (!__builtin_cpu_supports("fma")) return "FMA";
#  endif
#  if defined(__BMI2__)
    if (!__builtin_cpu_supports("bmi2")) return "BMI2";
#  endif
#  if defined(__POPCNT__)
    if (!__builtin_cpu_supports("popcnt")) return "POPCNT";
#  endif
#endif
    return nullptr;
}

} // namespace

int main(int argc, char* argv[]) {
#if defined(_WIN32)
    // Windows would also look for libraries and programs in the folder it was started in, which may be one full of
    // files from elsewhere. Not from here on, neither for this program nor for what it starts through cmd.
    SetDllDirectoryW(L"");
    SetEnvironmentVariableW(L"NoDefaultCurrentDirectoryInExePath", L"1");
#endif
    if (const char* f = missing_cpu_feature()) {
        std::cout << "info string ERROR: this CPU has no " << f << ". rsengine needs a 64-bit CPU with AVX2"
                     " (Intel 2013+ / AMD Ryzen 2017+) or a 64-bit ARM CPU (Apple Silicon)." << std::endl;
        std::cerr << "rsengine: unsupported CPU (missing " << f << "). Minimum: x86-64 with AVX2, or ARM64." << std::endl;
        return 1;
    }

    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);

    // fill the lookup tables
    rs::Bitboards::init();
    rs::Zobrist::init();
    rs::Eval::init();
    (void)rs::NNUE::global_network();

    // Use the trained network that comes with the engine. "setoption name EvalFile value <builtin>" switches back to
    // the built-in weights.
    const std::string default_net = load_default_network(argc > 0 ? argv[0] : nullptr);

    rs::UCI::Interface uci;
    uci.set_default_eval_file(default_net);

    // a single command can be given on the command line, e.g. "./rsengine bench" or "./rsengine perft 5"
    if (argc > 1) {
        std::string cmd;
        for (int i = 1; i < argc; ++i) {
            if (i > 1) cmd += " ";
            cmd += argv[i];
        }
        uci.process_line(cmd);
        return 0;
    }

    uci.loop();
    return 0;
}
