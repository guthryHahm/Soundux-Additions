// Run with g++ -std=c++17 tests/mounts.cpp -o /tmp/sx-mounts && /tmp/sx-mounts
#include "../src/helper/misc/mounts.hpp"
#include <cassert>
#include <fstream>
#include <unistd.h>

int main()
{
    using Soundux::Helpers::mountAvailable;
    char pattern[] = "/tmp/soundux-mounts-XXXXXX";
    auto directory = mkdtemp(pattern);
    assert(directory);
    const auto table = std::filesystem::path(directory) / "fstab";
    const auto mounts = std::filesystem::path(directory) / "mounts";
    std::ofstream(table) << "UUID=drive /mnt/Win\\040Disk ntfs-3g defaults,nofail 0 0\n";
    std::ofstream(mounts) << "/dev/test / ext4 rw 0 0\n";
    auto available = [&](const char *path) { return mountAvailable(path, table.c_str(), mounts.c_str()); };
    assert(available("/home/music"));
    assert(available("/mnt/Win Disk 2"));
    assert(!available("/mnt/Win Disk"));
    assert(!available("/mnt/Win Disk/music"));
    std::ofstream(mounts, std::ios::app) << "/dev/drive /mnt/Win\\040Disk fuseblk rw 0 0\n";
    assert(available("/mnt/Win Disk/music"));
    std::filesystem::remove_all(directory);
}
