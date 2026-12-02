# BarTab

I kept running out of Codex and Claude allowance at the worst possible moment, so I built a little widget that lives in the Windows 11 taskbar and tells me how much I've got left. It runs on Linux too, where it floats above your windows or docks into a panel.

![The widget embedded in the taskbar](docs/images/taskbar-widget.png)

There's no setup to speak of. If the Codex or Claude CLI is installed and you're signed in, BarTab asks it for your usage and that's it. You don't need API keys or to connect any accounts.

## Install

One line installs the latest release for your user (no admin rights), starts it, and sets it to start when you log in. After that it keeps itself up to date.

Windows, in PowerShell:

```powershell
irm https://github.com/AlessandroAU/BarTab/releases/latest/download/install.ps1 | iex
```

Linux (x86-64):

```sh
curl -fsSL https://github.com/AlessandroAU/BarTab/releases/latest/download/install.sh | bash
```

It goes in `%LOCALAPPDATA%\Programs\BarTab` with a Start menu shortcut, or `~/.local/share/BarTab` with a `bartab` command in `~/.local/bin` and an applications-menu entry. To skip start at login, add `-NoStartAtLogin` on Windows or `--no-start-at-login` on Linux; you can change it later from the right-click menu either way. Passing options looks like this:

```powershell
& ([scriptblock]::Create((irm https://github.com/AlessandroAU/BarTab/releases/latest/download/install.ps1))) -NoStartAtLogin
```

```sh
curl -fsSL https://github.com/AlessandroAU/BarTab/releases/latest/download/install.sh | bash -s -- --no-start-at-login
```

Both also take a version (`-Version 0.4.0`, `--version 0.4.0`) and an install folder (`-InstallDir`, `--dir`). If you'd rather read the script before running it, download it from the [latest release](https://github.com/AlessandroAU/BarTab/releases/latest) and run it from disk.

If you were running a copy you unzipped yourself (or one from back when BarTab was called UsageTracker), the installer stops it and takes over its start-at-login entry, so only the new install runs. It leaves that copy's files where they are and tells you the folder, so you can delete it.

To uninstall, right-click the widget and choose **Uninstall BarTab...**. On Windows you can also use **Settings → Apps → Installed apps**, or run the installer with `-Uninstall`; on Linux, `~/.local/share/BarTab/install.sh --uninstall`. Your settings are kept, in case you come back; delete `%LOCALAPPDATA%\BarTab` or `~/.config/BarTab` to remove them too.

## What it does

Each provider gets one row in a gap on the taskbar: a bar, the percentage you have left, and when it resets. For Codex that's whichever window is lowest. For Claude it's the overall weekly allowance and the Fable one, side by side.

Hover over it and a card slides up out of the taskbar with the full picture: every allowance window and when it resets, your plan, and for Codex your credits and earned resets ([MP4](docs/media/hover.mp4)).

![Hovering the taskbar widget grows the usage card out of the taskbar](docs/media/hover.gif)

Click it to open Settings. Changes show up on the taskbar and the hover card as you make them (the card stays pinned next to the window so you can see it). Save if you like it, Cancel if you don't ([MP4](docs/media/settings.mp4)).

![Opening Settings from the widget, enlarging the taskbar and hover card text, and saving](docs/media/settings.gif)

You don't have to use both providers. With both on you get two rows. With just Claude, it splits into General and Fable. With just Codex, you see the 5-hour and weekly windows ([MP4](docs/media/modes.mp4)).

![The taskbar widget and hover card switching between both providers, Claude only and Codex only](docs/media/modes.gif)

Turn providers on and off and set how often each one updates on the Providers page ([MP4](docs/media/providers.mp4)):

![Toggling Codex and Claude on the Providers page while the taskbar widget and pinned card follow](docs/media/providers.gif)

Right-click the widget or the tray icon for Settings, Start at boot, and Quit ([MP4](docs/media/menu.mp4)).

![Right-clicking the widget for the context menu, then choosing Settings](docs/media/menu.gif)

And when an allowance resets, the bar fills back up and you get some confetti. You earned it ([MP4](docs/media/reset.mp4)).

![Confetti bursting from the taskbar widget as a usage window resets](docs/media/reset.gif)

A few other things worth knowing:

- It picks up your light/dark mode, accent colour and UI font, and changes along with them. On Linux it uses your desktop's theme, accent and font. The widget uses a dark appearance when docked in GNOME's panel and follows the application theme when floating. Its hover card, settings and context menu follow the widget's theme.
- You can put it anywhere along the taskbar. It looks for free space next to your taskbar buttons and won't cover them.
- If you have more than one monitor, you can have a widget on each taskbar.
- If you've turned animations off in Windows, it turns them off too.
- It works from the keyboard: Tab moves between controls, the arrow keys move sliders, Enter activates and Escape closes.

## Getting started

You'll need the [Codex](https://github.com/openai/codex) CLI, the [Claude Code](https://docs.anthropic.com/en/docs/claude-code) CLI, or both, installed and signed in. BarTab looks for them on your PATH, in npm, Scoop, WinGet and Cargo installs, and inside the VS Code, Cursor and Windsurf extensions, so it'll most likely find them without help.

### Build from source on Windows 11

You'll need Visual Studio 2022 (with the "Desktop development with C++" workload) and CMake 3.22 or newer.

```powershell
git clone --recursive https://github.com/AlessandroAU/BarTab.git
cd BarTab
.\build.bat   # build, test and install to bin\
.\run.bat     # start it
```

You end up with one self-contained `bin\BarTab.exe`.

Drag the widget along the taskbar to move it. It settles into the nearest free space between taskbar buttons. To resize it, drag its left or right edge; the pointer changes when you're over an edge, and the opposite edge stays put. The new position and width are saved when you release the mouse. With Settings open, moving and resizing are part of the preview and follow Save or Cancel.

### Build from source on Linux

It runs on X11, and on Wayland desktops (GNOME, KDE and so on) through XWayland. On Debian or Ubuntu:

```sh
sudo apt install build-essential cmake ninja-build libx11-dev libxext-dev libxrandr-dev libxinerama-dev \
    libxcursor-dev libxi-dev libgl-dev libfontconfig-dev libglib2.0-dev libsqlite3-dev xvfb
git clone --recursive https://github.com/AlessandroAU/BarTab.git
cd BarTab
./build.sh && ./run.sh
```

Linux doesn't have a taskbar to sit in, so the widget floats. It first appears near the top of your primary monitor. Drag it wherever you want, or drop it onto a top or bottom panel and it'll dock there. Right-click for the menu.

Drag an edge or corner to resize the floating widget; the pointer changes to show the resize direction. When docked, drag its left or right edge to change the width while keeping the panel's height. The size is saved when you release the mouse. With Settings open, resizing is part of the preview and follows Save or Cancel.

### Usage API

BarTab serves a read-only Usage API on TCP 8787 and advertises it over mDNS. Any device on your local network can read the account names, local user IDs and provider allowances shared on that machine. Sharing is on by default. To opt out, turn off **Settings > General > Usage API** and choose **Save**. [Usage API and deployment](docs/fleet.md)

Run `bin/BarTabDashboard` on Linux or `bin\BarTabDashboard.exe` on Windows and open `http://localhost:8788/` to see the whole LAN. The dashboard discovers running widgets automatically.

## Settings

| Page | What's in it |
| --- | --- |
| **Appearance** | Taskbar text size, bold text, reset dates, widget width, position on the taskbar, every monitor and bar thickness. The hover card on or off, its text size, bold text and opacity. Bold text in Settings, 24-hour or 12-hour time, and reset appearance |
| **Providers** | Turn Codex and Claude on or off, update interval (15 seconds to 15 minutes), usage remaining or used, which of each provider's bars the taskbar shows, connection details |
| **General** | Usage API sharing, update checks and automatic installs, reset all settings |

Settings live in `%LOCALAPPDATA%\BarTab\settings.ini` (`~/.config/BarTab/` on Linux). If something gets messed up, start it with `run.bat --reset` or `./run.sh --reset` and you're back to the defaults.

BarTab used to be called UsageTracker. If you had that installed, the first time BarTab starts it moves your old settings over and updates the start-at-login entry to point at BarTab.

## Privacy

BarTab asks your installed CLIs for their usage numbers, and they fetch those from their own services using your existing sign-in. BarTab doesn't read or store your credentials, and it only keeps the numbers in memory.

The Usage API shares the current readings on your LAN while enabled. BarTab also checks for software updates. Once a day it asks GitHub for the latest BarTab release; the request carries nothing but BarTab's version. When there's a newer one you get a notification and an **Update to version ...** entry in the right-click menu. Installing downloads the new executable from the GitHub release, checks its signature, swaps it in and restarts BarTab. **Check for updates** and **Install updates automatically** are on by default. You can switch either off in General settings; existing saved choices are respected.

## Limitations

- On Windows it needs Windows 11 with the taskbar along the top or bottom of the screen. There's no macOS version yet.
- The percentages are based on what each provider reports, so don't treat them as an exact token count.
- I checked Claude's usage reporting against Claude Code 2.1.269. Anthropic could change it at any time.

## Development

[docs/development.md](docs/development.md) covers the architecture, the tests, the mock-provider debug build, and how the screenshots and clips in this README are made.
