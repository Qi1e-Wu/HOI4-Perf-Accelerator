#import <Foundation/Foundation.h>
#include "reader.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <charconv>
#include <string_view>
#include <fcntl.h>
#include <memory>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>
#include <vector>

namespace hoi4::warmup {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t chunk = 256 * 1024;
constexpr std::size_t max_entries = 60000;

// Only open fixed config files and regular assets under the Steam library.
// Never interpret a descriptor's path or execute anything from a mod.
struct File {
    int fd;
    struct stat info{};
    explicit File(const fs::path& path)
        : fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW_ANY | O_NONBLOCK)) {
        if (fd >= 0 && (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode))) {
            close(fd);
            fd = -1;
        }
    }
    ~File() {
        if (fd >= 0) close(fd);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
};

NSData* config(const fs::path& path) {
    File file(path);
    if (file.fd < 0 || file.info.st_size <= 0 || file.info.st_size > 1024 * 1024) return nil;
    auto* data = [NSMutableData dataWithLength:file.info.st_size];
    return read(file.fd, data.mutableBytes, data.length) == file.info.st_size ? data : nil;
}

std::vector<std::string> values(const fs::path& path, NSString* key) {
    auto* data = config(path);
    if (!data) return {};
    auto* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (!text) return {};
    auto* pattern =
        [NSString stringWithFormat:@"(?m)^[ \\t]*%@[ \\t]*=[ \\t]*\"([^\"\\r\\n]+)\"", key];
    auto* regex = [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:nil];
    std::vector<std::string> result;
    for (NSTextCheckingResult* m in [regex matchesInString:text
                                                   options:0
                                                     range:NSMakeRange(0, text.length)]) {
        result.emplace_back([text substringWithRange:[m rangeAtIndex:1]].UTF8String);
    }
    return result;
}

std::vector<fs::path> roots(const Paths& paths, Result& stats) {
    std::vector<fs::path> result;
    auto* data = config(paths.documents / "dlc_load.json");
    id json = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    NSArray* mods = [json isKindOfClass:NSDictionary.class] ? json[@"enabled_mods"] : nil;
    if ([mods isKindOfClass:NSArray.class]) {
        stats.playset_readable = true;
        std::set<std::string> ids;
        for (id name in mods.reverseObjectEnumerator) {
            if (![name isKindOfClass:NSString.class] || [name length] < 13 ||
                [name rangeOfString:@"^mod/ugc_[0-9]{1,20}\\.mod$"
                            options:NSRegularExpressionSearch]
                        .length != [name length]) {
                ++stats.skipped_mods;
                continue;
            }
            std::string number =
                [name substringWithRange:NSMakeRange(8, [name length] - 12)].UTF8String;
            if (!ids.insert(number).second) continue;
            auto root = paths.steamapps / "workshop/content/394360" / number;
            std::error_code ec;
            if (result.size() >= 256 || !fs::is_directory(fs::symlink_status(root, ec))) {
                ++stats.skipped_mods;
                continue;
            }
            result.push_back(root);
            ++stats.mods;
        }
    }
    result.push_back(paths.game());
    return result;
}

bool asset(std::string_view name, std::string_view language_suffix) {
    static constexpr std::string_view types[] = {
        ".txt", ".lua", ".csv", ".map", ".bmp", ".dds", ".gui",
        ".gfx", ".tga", ".yml", ".asset", ".shader", ".fx", ".fnt"};
    const auto dot = name.rfind('.');
    if (dot == name.npos ||
        std::find(std::begin(types), std::end(types), name.substr(dot)) == std::end(types))
        return false;
    return !name.starts_with("localisation/") || name.rfind("_l_") == name.npos ||
           name.ends_with(language_suffix);
}

struct NameHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
};

class Reader {
    const std::atomic_bool& cancelled;
    const Clock::time_point end;
    const std::uint64_t page = getpagesize();
    const std::uint64_t limit;
    const std::unique_ptr<char[]> buffer = std::make_unique<char[]>(chunk);
    Result& stats;
    std::unordered_set<std::string> seen;
    std::unordered_set<std::string, NameHash, std::equal_to<>> replaced;

    bool stop() {
        if (cancelled.load())
            stats.reason = "cancelled";
        else if (Clock::now() >= end)
            stats.reason = "timeout";
        else if (stats.page_bytes >= limit)
            stats.reason = "budget";
        else if (seen.size() >= max_entries)
            stats.reason = "file limit";
        return stats.reason != "complete";
    }

    void warm(const fs::path& path) {
        File f(path);
        if (f.fd < 0) {
            ++stats.errors;
            return;
        }
        std::uint64_t remaining = f.info.st_size;
        while (remaining && !stop()) {
            const auto size = std::min({remaining, limit - stats.page_bytes, std::uint64_t{chunk}});
            const auto n = read(f.fd, buffer.get(), size);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                ++stats.errors;
                break;
            }
            stats.bytes += n;
            stats.page_bytes += ((n + page - 1) / page) * page;
            remaining -= n;
        }
        if (!remaining && f.info.st_size > 0) ++stats.files;
    }

  public:
    Reader(Result& result, const std::atomic_bool& cancel, Limits limits)
        : cancelled(cancel), end(Clock::now() + limits.duration),
          limit(std::min(limits.bytes, file_budget) / page * page), stats(result) {}

    void run(const Paths& paths) {
        if (stop()) return;
        std::error_code ec;
        if (!fs::is_regular_file(paths.executable(), ec)) {
            stats.reason = "game not found";
            return;
        }
        const auto languages = values(paths.documents / "settings.txt", @"language");
        const std::string language = !languages.empty() && languages.front().starts_with("l_")
                                         ? languages.front().substr(2)
                                         : "english";
        const auto suffix = "_l_" + language + ".yml";
        for (const auto& root : roots(paths, stats)) {
            @autoreleasepool {
                // Later Workshop entries take priority. Keep very large optional
                // graphics, music, saves and other playsets out of the read list.
                for (const char* folder :
                     {"common", "events", "map", "history", "interface", "localisation", "gfx/FX",
                      "gfx/interface/topbar", "gfx/interface/mapicons", "gfx/flags"}) {
                    if (stop()) return;
                    bool skip = false;
                    fs::path prefix;
                    for (const auto& part : fs::path(folder)) {
                        prefix /= part;
                        if (replaced.contains(prefix.native()) ||
                            !fs::is_directory(fs::symlink_status(root / prefix, ec))) {
                            skip = true;
                            break;
                        }
                    }
                    if (skip) continue;
                    const auto dir = root / folder;
                    fs::recursive_directory_iterator it(
                        dir, fs::directory_options::skip_permission_denied, ec);
                    for (; it != fs::recursive_directory_iterator{}; it.increment(ec)) {
                        if (stop()) return;
                        // Iterator entries share their exact root prefix. Use a view only
                        // until increment; the deduplication set owns its own copy.
                        std::string_view relative = it->path().native();
                        const auto length = root.native().size();
                        if (!relative.starts_with(root.native()) || relative.size() <= length ||
                            relative[length] != '/') {
                            it.disable_recursion_pending();
                            ++stats.errors;
                            continue;
                        }
                        relative.remove_prefix(length + 1);
                        const auto base = relative.substr(relative.rfind('/') + 1);
                        if (it.depth() >= 16 || base.starts_with(".") || replaced.contains(relative)) {
                            it.disable_recursion_pending();
                            continue;
                        }
                        if (!asset(relative, suffix) ||
                            !fs::is_regular_file(it->symlink_status(ec)))
                            continue;
                        if (seen.emplace(relative).second) warm(it->path());
                    }
                    if (ec) ++stats.errors;
                }
                if (root != paths.game()) {
                    for (const auto& rel : values(root / "descriptor.mod", @"replace_path")) {
                        auto normalized = fs::path(rel).lexically_normal();
                        if (!normalized.has_filename()) normalized = normalized.parent_path();
                        replaced.insert(normalized.native());
                    }
                }
            }
        }
        stop();
    }
};
} // namespace

namespace {
std::string recent_text(const fs::path& path, const timespec& launch) {
    File file(path);
    const auto& m = file.info.st_mtimespec;
    if (file.fd < 0 || file.info.st_size <= 0 || m.tv_sec < launch.tv_sec ||
        (m.tv_sec == launch.tv_sec && m.tv_nsec < launch.tv_nsec))
        return {};
    // Only parse complete records from the newest part of the file.
    const auto count = std::min<off_t>(file.info.st_size, 512 * 1024);
    std::string text(count, '\0');
    if (pread(file.fd, text.data(), count, file.info.st_size - count) != count) return {};
    if (count != file.info.st_size) {
        auto first = text.find('\n');
        if (first == std::string::npos) return {};
        text.erase(0, first + 1);
    }
    return text;
}

template <typename Fn>
void records(std::string_view text, Fn callback) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        if (end == text.npos) return;
        auto line = text.substr(0, end);
        if (line.ends_with('\r')) line.remove_suffix(1);
        text.remove_prefix(end + 1);
        const auto sep = line.find("]: ");
        if (line.starts_with('[') && sep != line.npos)
            callback(line.substr(sep + 3));
    }
}

bool parse_count(std::string_view value, unsigned& out) {
    const auto end = value.data() + value.size();
    auto [next, error] = std::from_chars(value.data(), end, out);
    return error == std::errc{} && next == end;
}
} // namespace

BootSummary last_boot(const Paths& paths) {
    const auto logs = paths.documents / "logs";
    File revision(logs / "code_revisions.log");
    if (revision.fd < 0 || revision.info.st_size <= 0) return {};
    const auto launch = revision.info.st_mtimespec;
    BootSummary result;
    result.unix_seconds = launch.tv_sec;
    unsigned count = 0, mods = 0, loaded = 0, starts = 0, counts = 0;
    records(recent_text(logs / "system.log", launch), [&](std::string_view line) {
        constexpr std::string_view prefix = "Active Mod Count: ";
        if (line.starts_with(prefix) && parse_count(line.substr(prefix.size()), count))
            ++counts;
        if (line.starts_with("Active Mod: ")) ++mods;
        if (line == "Active Mod: HOI4 Mac Runtime") ++loaded;
    });
    records(recent_text(logs / "setup.log", launch), [&](std::string_view line) {
        constexpr std::string_view prefix = "Startup time: ";
        if (line.starts_with(prefix) && line.ends_with("ms") &&
            parse_count(line.substr(prefix.size(), line.size() - prefix.size() - 2),
                        result.startup_ms))
            ++starts;
    });
    if (starts != 1 || !result.startup_ms || counts != 1 || mods != count || loaded > 1) return {};
    result.mods = mods;
    result.loaded = loaded == 1;
    const auto game = recent_text(logs / "game.log", launch);
    const auto entry = game.rfind("[[ Launching SINGLEPLAYER-game ]]");
    if (result.loaded && entry != game.npos) {
        unsigned checks = 0;
        records(std::string_view(game).substr(entry), [&](std::string_view line) {
            if (line == "MAC_RUNTIME_V2 map_start") ++checks;
        });
        result.map_marker = checks == 1;
    }
    // A restart concurrent with this read invalidates the entire summary.
    File again(logs / "code_revisions.log");
    if (again.fd < 0 || again.info.st_ino != revision.info.st_ino ||
        again.info.st_mtimespec.tv_sec != launch.tv_sec ||
        again.info.st_mtimespec.tv_nsec != launch.tv_nsec)
        return {};
    return result;
}

Paths default_paths() {
    fs::path home(NSHomeDirectory().fileSystemRepresentation);
    return {home / "Library/Application Support/Steam/steamapps",
            home / "Documents/Paradox Interactive/Hearts of Iron IV"};
}

Result read_assets(const Paths& paths, const std::atomic_bool& cancelled, Limits limits) {
    Result result;
    const auto start = Clock::now();
    @autoreleasepool {
        try {
            Reader(result, cancelled, limits).run(paths);
        } catch (const std::exception&) {
            result.reason = "read error";
            ++result.errors;
        }
    }
    result.seconds = std::chrono::duration<double>(Clock::now() - start).count();
    return result;
}
} // namespace hoi4::warmup
