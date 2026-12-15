#include "air_loader.hpp"
#include "check.hpp"

#include <string_view>

using hoi4::native::AirLibrary;

int main(int argc, char** argv) {
    CHECK(argc == 2);
    using Status = AirLibrary::Status;
    const std::string_view mode(argv[1]);
    CHECK(mode == "ready" || mode == "missing" || mode == "failed" || mode == "incompatible");
    const auto expected = mode == "ready" ? Status::ready :
                          mode == "missing" ? Status::missing :
                          mode == "failed" ? Status::failed : Status::incompatible;
    for (unsigned round = 0; round < 3; ++round) {
        AirLibrary lib;
        CHECK(lib.status() == expected);
        const auto* api = lib.api();
        if (expected != Status::ready) {
            CHECK(!api);
            continue;
        }
        HpaFrame frame{};
        CHECK(api && api->base.begin(&frame) == HPA_OK);
        {
            AirLibrary other;
            HpaFrame conflict{};
            CHECK(other.api() && other.api()->base.begin(&conflict) == HPA_BUSY);
        }
        const uint32_t size = 1;
        const HpaWing wing{1, 1, 1, 1};
        const int32_t target = 0;
        const HpaAirRoster roster{2, 1, 1, 1, &size, &wing, &target};
        uint64_t words[2]{};
        CHECK(api->prepare_air(frame, &roster, words, 2) == HPA_OK);
        CHECK(words[0] == 1 && words[1] == 0);
        CHECK(api->base.end(frame) == HPA_OK);
    }
}
