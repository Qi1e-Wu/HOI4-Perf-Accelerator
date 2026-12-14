#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hoi4::warmup {
namespace fs = std::filesystem;
constexpr std::uint64_t MiB = 1u << 20;
// Leave headroom for AppKit, file names, and filesystem metadata. Don't pin pages.
constexpr auto total_budget = 2048 * MiB;
constexpr auto file_budget = total_budget - 256 * MiB;

struct Paths {
    fs::path steamapps;
    fs::path documents;
    fs::path game() const { return steamapps / "common/Hearts of Iron IV"; }
    fs::path executable() const { return game() / "hoi4.app/Contents/MacOS/hoi4"; }
};

struct Result {
    std::uint64_t bytes = 0, page_bytes = 0;
    unsigned files = 0, mods = 0, skipped_mods = 0, errors = 0;
    bool playset_readable = false;
    double seconds = 0;
    std::string reason = "complete";
};

struct Limits {
    std::uint64_t bytes = file_budget;
    std::chrono::seconds duration{15};
};

// Used with NSWorkspace notifications. Only consider a newly launched game in
// the selected Steam library. A later activation must not rewarm a running game.
struct Session {
    int pid = 0;
    bool paused = false;

    bool enter(const Paths& paths, const fs::path& executable, int candidate, double age) {
        if (candidate <= 0 || candidate == pid || executable != paths.executable() || age > 20)
            return false;
        pid = candidate;
        return !paused;
    }
    bool leave(int candidate) {
        if (!pid || pid != candidate) return false;
        pid = 0;
        return true;
    }
};

struct BootSummary {
    std::int64_t unix_seconds = 0;
    unsigned startup_ms = 0, mods = 0;
    bool loaded = false, map_marker = false;
};

// Most recent default-profile log set, independent of helper launch events.
// A script marker alone does not verify a graphics assignment or a speedup.
BootSummary last_boot(const Paths& paths);
Paths default_paths();
Result read_assets(const Paths& paths, const std::atomic_bool& cancelled, Limits limits = {});
} // namespace hoi4::warmup
