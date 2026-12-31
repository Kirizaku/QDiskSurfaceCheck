# Third-party notices

## Qt 5.15 and Qt 6

Qt provides the graphical interface and background tasks. The project
uses Qt Core, Gui, Widgets, Concurrent and Svg. These modules are available under
open-source terms including LGPL-3.0 and GPL-3.0. See
[Qt licensing](https://www.qt.io/development/qt-framework/qt-licensing)
and the distribution's license notices for the Qt binaries in use.

## smartmontools

smartmontools is an external tool for SMART data. The Windows ZIPs
include the upstream smartmontools 7.5 `smartctl.exe` and drive database.
The original license, author notices, and corresponding source archive
are in `licenses/smartmontools/`. Linux packages use
the installed executable. See the [upstream release](https://github.com/smartmontools/smartmontools/releases/tag/RELEASE_7_5).

## Acknowledgements

WHDD and Victoria inspired the scan workflow.
QDisk Surface Check does not include their source code or program binaries.

## Linux packages

Native Linux packages use libraries provided by the distribution. The
AppImage includes runtime libraries and their distribution notices under
`usr/share/doc/qdisksurfacecheck/bundled-licenses/`.
