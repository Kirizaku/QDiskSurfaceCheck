#include "authorized_disk.hpp"
#include "privileged_client.hpp"

std::unique_ptr<Device> openGuiDisk(const std::filesystem::path& path, bool direct, PrivilegedClient* privileged) {
#ifdef __linux__
    if (privileged) return privileged->openDisk(path, direct);
#else
    (void)privileged;
#endif
    return openDisk(path, direct);
}
