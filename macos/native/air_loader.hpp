#pragma once

#include "compute.h"

namespace hoi4::native {
// Construction resolves our packaged sibling only. The cooperating host must
// end all sessions before destroying the library object.
class AirLibrary {
public:
    enum class Status { ready, missing, failed, incompatible };
    AirLibrary() noexcept;
    ~AirLibrary();
    AirLibrary(const AirLibrary&) = delete;
    AirLibrary& operator=(const AirLibrary&) = delete;

    [[nodiscard]] Status status() const noexcept { return status_; }
    [[nodiscard]] const HpaApiV2* api() const noexcept { return api_; }

private:
    void* handle_ = nullptr;
    const HpaApiV2* api_ = nullptr;
    Status status_ = Status::failed;
};
} // namespace hoi4::native
