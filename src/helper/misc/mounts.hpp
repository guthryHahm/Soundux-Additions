#pragma once

#include <filesystem>
#if defined(__linux__)
#include <mntent.h>
#include <memory>
#endif

namespace Soundux::Helpers
{
#if defined(__linux__)
    // A missing volume may leave an ordinary, empty mount directory behind.
    inline bool mountAvailable(const std::filesystem::path &directory,
                               const char *table = "/etc/fstab", const char *mounts = "/proc/self/mounts")
    {
        using File = std::unique_ptr<FILE, decltype(&endmntent)>;
        File config(setmntent(table, "r"), endmntent);
        if (!config)
            return true;
        const auto path = directory.lexically_normal();
        mntent entry{};
        char buffer[8192];
        while (getmntent_r(config.get(), &entry, buffer, sizeof(buffer)))
        {
            const std::filesystem::path mount(entry.mnt_dir);
            if (!mount.is_absolute() || mount == "/")
                continue;
            const auto relative = path.lexically_relative(mount);
            if (relative.empty() || *relative.begin() == "..")
                continue;

            File active(setmntent(mounts, "r"), endmntent);
            if (!active)
                return false;
            mntent current{};
            char line[8192];
            bool found = false;
            while (getmntent_r(active.get(), &current, line, sizeof(line)))
            {
                if (mount == current.mnt_dir)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
                return false;
        }
        return true;
    }
#else
    inline bool mountAvailable(const std::filesystem::path &) { return true; }
#endif
}
