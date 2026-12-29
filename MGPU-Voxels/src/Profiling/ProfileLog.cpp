#include "ProfileLog.h"
#include <cstdlib>

namespace Profiling {
    namespace fs = std::filesystem;

    static fs::path EnvironmentPath(const wchar_t* name) {
        size_t length = 0;
        if (_wgetenv_s(&length, nullptr, 0, name) || length < 2) return {};
        std::wstring value(length, L'\0');
        if (_wgetenv_s(&length, value.data(), value.size(), name)) return {};
        return value.c_str();
    }

    fs::path ProfileLog::Directory() {
        auto path = EnvironmentPath(L"MGPU_PROFILE_DIR");
        if (!path.empty()) return path;
        path = EnvironmentPath(L"LOCALAPPDATA");
        if (path.empty()) return L"Profiles";
        return path / L"MGPU-Voxels" / L"Profiles";
    }

    ProfileLog::ProfileLog(const fs::path& destination)
        : destination_(destination), partial_(destination) {
        partial_ += L".part";
        std::error_code error;
        if (destination.has_parent_path()) fs::create_directories(destination.parent_path(), error);
        if (error) return;
        if (fs::exists(destination_, error) || error) return;
        if (fs::exists(partial_, error) || error) return;
        stream_.open(partial_);
        if (!stream_) return;
        WriteHeader(stream_);
        stream_.flush();
    }

    bool ProfileLog::Append(const Sample& sample) {
        WriteRow(stream_, sample);
        if (++rows_ % 120 == 0) stream_.flush();
        return stream_.good();
    }

    bool ProfileLog::Finish() {
        stream_.close();
        if (!stream_) return false;
        std::error_code error;
        if (rows_) fs::rename(partial_, destination_, error);
        else fs::remove(partial_, error); // An immediate start/stop has no samples to analyse.
        return !error;
    }
}
