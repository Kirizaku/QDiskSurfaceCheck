# QDisk Surface Check

[English](README.md) | [Русский](README.ru.md)

An open-source disk diagnostic tool for Windows and Linux. Check read speeds, find unreadable blocks and view SMART data without writing to the disk.

![QDisk Surface Check](https://github.com/user-attachments/assets/0dde5f23-c40d-4a80-942a-1579be5977b7)

## Features

- **Surface scan** — scan the whole disk or a range of sectors. Pause and resume as needed.
- **Block map** — hover over a cell to see its sector range (LBA) and read time.
- **Speed graph** — compare read speeds across the disk.
- **Sector viewer** — inspect individual sectors in hex and ASCII.
- **SMART** — check temperature, power-on hours and estimated SSD life remaining when the drive reports wear data.

## Downloads

Choose a package from [GitHub Releases](../../releases).

| System | Package |
| --- | --- |
| Windows 10/11 x64 | `windows-10-and-newer-x64-qt6` |
| Windows 7 SP1 and later, x64 | `windows-7-and-newer-x64-qt5` |
| Windows 7 SP1 and later, x86 | `windows-7-and-newer-x86-qt5` |
| Debian 13, Ubuntu 24.04 LTS, Ubuntu 26.04 LTS | DEB (x86_64) |
| Fedora 45 | RPM (x86_64) |
| Other Linux distributions | AppImage (x86_64) |

**Windows** — extract the entire ZIP and run `qdisksurfacecheck.exe`. The archive includes smartmontools. The Qt 6 build requires the Visual C++ x64 Redistributable. For Windows 7, install the Visual C++ 2019 Redistributable (14.29) matching the archive architecture and update the Universal CRT.

**Linux** — run the app as a regular user and approve disk access when prompted. Install `pkexec` for authorization and `smartmontools` for SMART. To run the AppImage, open a terminal in the download folder and run

```sh
chmod +x qdisksurfacecheck-*.AppImage
./qdisksurfacecheck-*.AppImage
```

## Reading the block map

Select a disk and click **Scan**. Each cell represents one read request.

- **Dark red (≥ 500 ms)** — the read was slow but successful.
- **Blue with a white cross** — an I/O error. Timeouts and short reads are counted separately.

The default request size is 128 KiB, or 256 sectors on a disk with 512-byte logical sectors. To narrow down a failed read, scan the affected LBA range again with **Sectors per request** set to **1**.

## Build from source

Requires CMake 3.16+, a C++17 compiler and Qt 6 or Qt 5.15 with Widgets, Concurrent, SVG and Linguist tools.

On Debian 13 and Ubuntu 24.04/26.04, install the Qt 6 build dependencies first.

```sh
sudo apt install build-essential cmake qt6-base-dev qt6-svg-dev qt6-l10n-tools libgl-dev libglx-dev
```

Run from the project root. For Qt 5.15, add `-DQDISK_SURFACE_CHECK_QT_MAJOR=5` to the first command.

```sh
cmake -S . -B out -DCMAKE_BUILD_TYPE=Release
cmake --build out --config Release
```

These commands use `out` as the build directory.

## License

[GNU GPL v3](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)
