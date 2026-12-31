#pragma once

#include "device.hpp"

class PrivilegedClient;
std::unique_ptr<Device> openGuiDisk(const std::filesystem::path& path, bool direct, PrivilegedClient* privileged = nullptr);
