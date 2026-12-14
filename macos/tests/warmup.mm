#include "check.hpp"
#include "reader.hpp"

#include <fstream>
#include <unistd.h>

using namespace hoi4::warmup;

namespace {
void write_file(const fs::path& path, const std::string& contents) {
    fs::create_directories(path.parent_path());
    std::ofstream f(path);
    CHECK(f << contents);
}

void sessions(const Paths& paths) {
    Session s;
    auto game = paths.executable();
    CHECK(!s.enter(paths, "/unrelated/hoi4", 123, 0));
    CHECK(!s.enter(paths, game, -1, 0));
    CHECK(!s.enter(paths, game, 123, 600)); // don't warm in mid-game
    CHECK(s.enter(paths, game, 123, 1));
    CHECK(!s.enter(paths, game, 123, 2)); // duplicate notifications
    CHECK(!s.leave(456));
    CHECK(s.leave(123));
    s.paused = true;
    CHECK(!s.enter(paths, game, 124, 1));
    s.paused = false;
    CHECK(!s.enter(paths, game, 124, 2));
    CHECK(s.leave(124));
    CHECK(s.enter(paths, game, 123, 0)); // PID reuse after termination
}

void playset(const Paths& paths) {
    const std::atomic_bool running{false};
    CHECK(read_assets(paths, running).reason == "game not found");
    const auto base = paths.game();
    const auto workshop = paths.steamapps / "workshop/content/394360";
    write_file(paths.executable(), "fixture");
    write_file(base / "common/tech/a.txt", "original");
    write_file(base / "common/flags/b.txt", "overridden");
    write_file(base / "gfx/interface/topbar/blank.dds", "unused");
    write_file(base / "localisation/english/unit_l_english.yml", "wrong language");
    write_file(base / "localisation/simp_chinese/unit_l_simp_chinese.yml", "zh");
    write_file(base / "events/active.txt", "event");
    write_file(base / "events/ignore.bin", "ignore");
    write_file(base / "music/ignore.txt", "ignore");
    write_file(paths.documents / "settings.txt", "language=\"l_simp_chinese\"\r\n");
    write_file(paths.documents / "save games/test.hoi4", "save");
    fs::create_symlink(paths.documents / "save games/test.hoi4", base / "events/other.txt");
    fs::create_directory_symlink(base / "music", base / "events/redirect");
    write_file(workshop / "15/common/flags/b.txt", "mod");
    write_file(workshop / "15/descriptor.mod",
               "replace_path=\"common/tech\"\nreplace_path=\"gfx/interface\"\n");
    write_file(workshop / "17/common/flags/b.txt", "unselected");
    auto load = paths.documents / "dlc_load.json";
    write_file(
        load,
        R"({"enabled_mods":["mod/ugc_15.mod","mod/ugc_15.mod","mod/ugc_../../.mod","","mod/ugc_16.mod"]})");
    auto r = read_assets(paths, running);
    CHECK(r.playset_readable && r.mods == 1 && r.skipped_mods == 3);
    CHECK(r.files == 3 && r.bytes == 10 && r.reason == "complete");
    CHECK(r.page_bytes == 3u * getpagesize());
    // No manifest is reused across launches, even after an in-place edit.
    write_file(workshop / "15/common/flags/b.txt", "changed!");
    CHECK(read_assets(paths, running).bytes == 15);
    write_file(load, R"({"enabled_mods":[]})");
    CHECK(read_assets(paths, running).files == 5);
    write_file(load, "invalid");
    r = read_assets(paths, running);
    CHECK(!r.playset_readable && r.files == 5);
    CHECK(read_assets(paths, std::atomic_bool{true}).reason == "cancelled");
    CHECK(read_assets(paths, running, {file_budget, std::chrono::seconds(0)}).reason == "timeout");
    CHECK(read_assets(paths, running, {0}).bytes == 0);
    write_file(base / "common/flags/b.txt", std::string(512 * 1024, 'x'));
    for (auto bytes : {1u, 16384u, 300000u}) {
        r = read_assets(paths, running, {bytes});
        CHECK(r.page_bytes <= bytes && r.bytes <= r.page_bytes && r.reason == "budget");
    }
}
} // namespace

int main() {
    auto path = (fs::temp_directory_path() / "hoi4-warmup-XXXXXX").string();
    CHECK(mkdtemp(path.data()));
    const auto root = fs::canonical(path);
    const Paths paths{root / "steamapps", root / "documents"};
    sessions(paths);
    playset(paths);
    fs::remove_all(root);
}
