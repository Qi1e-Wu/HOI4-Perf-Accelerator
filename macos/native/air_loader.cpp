#include "air_loader.hpp"

#include <dlfcn.h>
#include <filesystem>

namespace hoi4::native {
namespace {
// The host owns and trusts the installation directory and both libraries.
const char image_marker = 0;
} // namespace

AirLibrary::AirLibrary() noexcept {
    namespace fs = std::filesystem;
    try {
        Dl_info info{};
        if (!dladdr(&image_marker, &info) || !info.dli_fname) return;
        const fs::path image(info.dli_fname);
        if (!image.is_absolute()) return;
        const auto path = fs::canonical(image).parent_path() / "libhoi4_compute.dylib";
        const auto file = fs::symlink_status(path);
        if (!fs::exists(file)) {
            status_ = Status::missing;
            return;
        }
        if (!fs::is_regular_file(file)) return;
        handle_ = dlopen(path.c_str(), RTLD_LOCAL | RTLD_NOW | RTLD_FIRST);
        if (!handle_) return;
        status_ = Status::incompatible;
        const auto get = reinterpret_cast<HpaGetApi>(dlsym(handle_, "hpa_get_api"));
        if (!get) return;
        const auto* base = get(HPA_ABI_V2, sizeof(HpaApiV2));
        if (!base || base->version != HPA_ABI_V2 || base->bytes != sizeof(HpaApiV2) ||
            !base->begin || !base->advance || !base->end) return;
        const auto* v2 = reinterpret_cast<const HpaApiV2*>(base);
        if (!v2->prepare_air) return;
        api_ = v2;
        status_ = Status::ready;
    } catch (...) {
        status_ = Status::failed;
    }
}

AirLibrary::~AirLibrary() {
    if (handle_) dlclose(handle_);
}
} // namespace hoi4::native
