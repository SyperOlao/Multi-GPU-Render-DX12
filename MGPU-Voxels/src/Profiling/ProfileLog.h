#pragma once
#include "ProfileData.h"
#include <filesystem>
#include <fstream>

namespace Profiling {
    // Owned by the session and its outstanding GPU frames. Only complete files are discoverable.
    class ProfileLog {
    public:
        static std::filesystem::path Directory();
        explicit ProfileLog(const std::filesystem::path& destination);
        bool Ready() const { return stream_.is_open() && stream_.good(); }
        bool Append(const Sample& sample);
        bool Finish();

    private:
        std::filesystem::path destination_, partial_;
        std::ofstream stream_;
        unsigned rows_ = 0;
    };
}
