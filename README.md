# MouseJiggler

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Platform: Windows](https://img.shields.io/badge/Platform-Windows%2010%20%7C%2011-0078D4.svg)](#requirements)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C.svg)](#tech-stack)

MouseJiggler is a tiny, dependency-free Windows application that lives in the
notification area and keeps your machine from being considered idle. Once every
configured interval it nudges the mouse pointer by a few pixels, alternating the
direction so the pointer ends up exactly where the user left it.

It is a native Win32 program written in C++20, built with CMake, and it does not
require a runtime, framework, or installer - a single `MouseJiggler.exe` is all
you need.

## Features

- **Lives in the notification area** - no console window, no taskbar button.
- **Configurable cadence** - jiggle every 1-3600 seconds and move 1-1000 pixels
  per jiggle.
- **Non-disruptive movement** - the pointer moves `+distance`, then `-distance`,
  so it returns to its original position and never clicks or scrolls.
- **Tray controls** - start/stop, pick a frequency preset, enter a custom
  frequency, or exit from the right-click menu; double-click the icon to toggle.
- **Single instance per session** - a named mutex prevents duplicate processes.
- **Resilient** - re-adds its icon when Explorer restarts, and keeps retrying
  while the workstation is locked instead of exiting.
- **Console-friendly** - `--verbose` prints timestamped status output to the
  console that launched the app.
- **CapsLock layout switching** - optional mode that turns CapsLock into a
  keyboard layout switcher instead of a case-lock key (`--capslock-layout` or
  the tray menu).

## Tech Stack

| Layer | Choice |
| --- | --- |
| Language | C++20 |
| Platform API | Win32 (`user32`, `shell32`), `SendInput`, `Shell_NotifyIcon` |
| Build system | CMake (>= 3.21 for presets, >= 3.10 for the build script); Ninja or the Visual Studio generator |
| Toolchain | MSVC (Visual Studio 2022 or newer) |
| Dependencies | None (Windows SDK only) |

## Requirements

- Windows 10 or Windows 11 (x64 or x86)
- Visual Studio 2022 or newer with the **Desktop development with C++** workload
  (MSVC compiler and Windows SDK)
- CMake 3.21 or newer to use the provided presets (the build script itself
  requires 3.10)
- Ninja (bundled with Visual Studio) if you want to use the provided presets

## Installation

Prebuilt binaries are attached to [GitHub Releases](../../releases): download
`MouseJiggler-v<version>-win-x64.zip`, extract `MouseJiggler.exe`, and run it.

To build from source:

```powershell
git clone https://github.com/wolodyx/MouseJiggler.git
cd MouseJiggler
mkdir build
cd build
cmake ..
cmake --build . --config Release
```

The result is `.\build\Release\MouseJiggler.exe`.

There is no installer: copy `MouseJiggler.exe` anywhere you like and run it. To
start it with Windows, create a shortcut in
`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup`.

## Usage

Start the application by double-clicking `MouseJiggler.exe` or by running it from
a terminal. It immediately adds an icon to the notification area and begins
jiggling with the default settings.

### Command-line options

```text
Usage: MouseJiggler [--interval <seconds>] [--distance <pixels>] [--verbose]
                   [--capslock-layout]
```

| Option | Description | Default |
| --- | --- | --- |
| `-i`, `--interval <seconds>` | Seconds between jiggles (1-3600). | `5` |
| `-d`, `--distance <pixels>` | Pixels moved per jiggle (1-1000). | `2` |
| `-v`, `--verbose` | Print timestamped status output. | disabled |
| `--capslock-layout` | Use CapsLock to switch keyboard layouts instead of toggling case lock. | disabled |
| `-h`, `--help`, `/?` | Show usage and exit. | - |

### Notification-area menu

Right-click the icon to open the menu:

| Command | Behavior |
| --- | --- |
| **Start** / **Stop** | Enables or disables jiggling. The check mark shows the current state. Double-clicking the icon does the same. |
| **Frequency** | Choose a preset (1, 2, 5, 10, 30 or 60 seconds) or **Custom...** to enter any interval from 1 to 3600 seconds. |
| **CapsLock layout: on/off** | Toggle the optional mode that makes CapsLock switch the active keyboard layout. The check mark shows the current state. |
| **Exit** | Stops the timer, removes the icon, and quits. |

The tooltip shows whether jiggling is currently enabled or disabled. Pressing
`Ctrl+C` in the console that launched the app also shuts it down cleanly.

## Contributing

Contributions are welcome.

## License

Released under the [MIT License](LICENSE).
