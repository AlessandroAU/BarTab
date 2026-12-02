#!/bin/sh
# Installs the latest BarTab release for the current user, or removes it.
#
#   curl -fsSL https://github.com/AlessandroAU/BarTab/releases/latest/download/install.sh | bash
#
# Options go after `bash -s --`, or as the matching environment variable:
#
#   --uninstall          BARTAB_UNINSTALL=1         Remove BarTab; settings are kept.
#   --no-start-at-login  BARTAB_NO_START_AT_LOGIN=1 Do not start BarTab when you log in.
#   --no-launch          BARTAB_NO_LAUNCH=1         Do not start BarTab after installing.
#   --version 0.4.0      BARTAB_VERSION=0.4.0       Install that release, not the latest.
#   --dir PATH           BARTAB_INSTALL_DIR         Install there, not ~/.local/share/BarTab.
#                        BARTAB_DOWNLOAD_BASE       Fetch the release files from this URL or folder.
#
# Everything runs inside main, called on the last line, so a download cut
# short runs nothing.
set -eu

repository=https://github.com/AlessandroAU/BarTab
asset=BarTab-linux-x64

say() { printf '%s\n' "$*"; }
fail() {
    printf 'BarTab: %s\n' "$*" >&2
    exit 1
}
flag() {
    case "${1:-}" in 1 | true | yes) return 0 ;; *) return 1 ;; esac
}

# Processes running an executable at $1, by /proc/<pid>/exe, so a copy started
# elsewhere is left alone.
running_from() {
    for link in /proc/[0-9]*/exe; do
        [ "$(readlink "$link" 2>/dev/null)" = "$1" ] || continue
        pid=${link#/proc/}
        printf '%s\n' "${pid%/exe}"
    done
}
# Whether a process is still running: a zombie has exited, though no parent
# has collected it yet (a container's first process may never do so).
alive() {
    kill -0 "$1" 2>/dev/null && ! grep -q '^[0-9]* (.*) Z' "/proc/$1/stat" 2>/dev/null
}
# Waits up to five seconds for the processes given to exit; false if any remain.
await_exit() {
    tries=0
    while [ $tries -lt 50 ]; do
        alive=0
        for pid in "$@"; do alive "$pid" && alive=1; done
        [ $alive -eq 1 ] || return 0
        sleep 0.1
        tries=$((tries + 1))
    done
    return 1
}
# Stops what runs from the install folder. --anywhere adds a BarTab started
# from elsewhere, or an old UsageTracker, since only one can run at a time.
# --grace first gives a copy that is quitting (after its menu's Uninstall) a
# moment to finish.
stop_bartab() {
    mode=${1:-}
    pids="$(running_from "$directory/BarTab") $(running_from "$directory/BarTabDashboard")"
    if [ "$mode" = --anywhere ] && command -v pgrep >/dev/null 2>&1; then
        pids="$pids $(pgrep -x BarTab -u "$(id -u)" || true) $(pgrep -x UsageTracker -u "$(id -u)" || true)"
    fi
    # Word splitting is wanted: one PID per word.
    # shellcheck disable=SC2086
    set -- $pids
    [ $# -gt 0 ] || return 0
    if [ "$mode" = --grace ] && await_exit "$@"; then
        return 0
    fi
    say "Stopping the running BarTab..."
    kill "$@" 2>/dev/null || true
    await_exit "$@" || kill -9 "$@" 2>/dev/null || true
}
# Folders holding another copy: an unpacked release, or one from when the app
# was called UsageTracker, found by its autostart entry or because it runs.
# The install stops them and takes over the autostart entry; their files stay.
other_copies() {
    {
        for entry in "$config/autostart/BarTab.desktop" "$config/autostart/UsageTracker.desktop"; do
            [ -f "$entry" ] || continue
            sed -n -e 's/^Exec *= *"\([^"]*\)".*/\1/p' -e 's/^Exec *= *\([^" ][^ ]*\).*/\1/p' "$entry" | head -n 1
        done
        if command -v pgrep >/dev/null 2>&1; then
            for pid in $(pgrep -x BarTab -u "$(id -u)" || true) $(pgrep -x UsageTracker -u "$(id -u)" || true); do
                readlink "/proc/$pid/exe" 2>/dev/null || true
            done
        fi
    } | while IFS= read -r path; do
        case "$path" in "$directory"/* | "") continue ;; esac
        [ -f "$path" ] && dirname "$path"
    done | sort -u
}

# Runs BarTab with one argument; its exit code. A release from before the
# argument existed would start the app instead, so it gets 15 seconds.
run_bartab() {
    "$directory/BarTab" "$1" </dev/null >/dev/null 2>&1 &
    pid=$!
    tries=0
    while alive "$pid"; do
        if [ $tries -ge 150 ]; then
            kill "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
            return 1
        fi
        sleep 0.1
        tries=$((tries + 1))
    done
    wait "$pid"
}

# Removes a link only when it still points into the install folder.
remove_link() {
    if [ -L "$1" ]; then
        case "$(readlink "$1")" in "$directory"/*) rm -f "$1" ;; esac
    fi
}

fetch() {
    if [ -d "$base" ]; then
        cp "$base/$1" "$2"
    elif command -v curl >/dev/null 2>&1; then
        curl -fsSL --proto '=https,http' -o "$2" "$base/$1"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -O "$2" "$base/$1"
    else
        fail "Downloading needs curl or wget."
    fi
}

uninstall() {
    stop_bartab --grace
    if ! { [ -x "$directory/BarTab" ] && run_bartab --no-start-at-login; }; then
        # No working executable to ask: remove what it would have.
        rm -f "$config/autostart/BarTab.desktop" "$config/autostart/UsageTracker.desktop"
    fi
    remove_link "$bin/bartab"
    remove_link "$bin/bartab-dashboard"
    rm -f "$applications/bartab.desktop"
    rm -rf "$directory"
    say "BarTab is uninstalled."
    if [ -d "$config/BarTab" ]; then
        say "Your settings are still in $config/BarTab; delete that folder to remove them too."
    fi
}

install() {
    [ "$(uname -s)" = Linux ] || fail "There is no BarTab release for $(uname -s) yet; see $repository."
    case "$(uname -m)" in
    x86_64 | amd64) ;;
    *) fail "BarTab releases are built for x86-64; this is $(uname -m). See $repository to build it." ;;
    esac
    command -v tar >/dev/null 2>&1 || fail "Installing needs tar."

    temporary=$(mktemp -d)
    trap 'rm -rf "$temporary"' EXIT INT TERM
    say "Downloading BarTab from $base..."
    fetch "$asset.tar.gz" "$temporary/$asset.tar.gz"
    tar -xzf "$temporary/$asset.tar.gz" -C "$temporary"
    source="$temporary/$asset"
    [ -f "$source/BarTab" ] || fail "The download did not contain BarTab."

    others=$(other_copies)
    stop_bartab --anywhere
    mkdir -p "$directory"
    # Each file goes in beside its old copy and is renamed over it.
    for file in BarTab BarTabDashboard bartab.png; do
        [ -f "$source/$file" ] || continue
        cp "$source/$file" "$directory/.$file.new"
        mv -f "$directory/.$file.new" "$directory/$file"
    done
    chmod 755 "$directory/BarTab"
    [ ! -f "$directory/BarTabDashboard" ] || chmod 755 "$directory/BarTabDashboard"
    if [ -d "$source/licenses" ]; then
        rm -rf "$directory/licenses"
        cp -R "$source/licenses" "$directory/licenses"
    fi
    # A copy of this script, so uninstalling (from the widget's menu, too)
    # works without a download.
    if fetch install.sh "$directory/.install.sh.new" 2>/dev/null; then
        mv -f "$directory/.install.sh.new" "$directory/install.sh"
        chmod 755 "$directory/install.sh"
    else
        rm -f "$directory/.install.sh.new"
    fi

    mkdir -p "$bin" "$applications"
    ln -sfn "$directory/BarTab" "$bin/bartab"
    [ ! -f "$directory/BarTabDashboard" ] || ln -sfn "$directory/BarTabDashboard" "$bin/bartab-dashboard"
    {
        printf '[Desktop Entry]\nType=Application\nName=BarTab\n'
        printf 'Comment=Codex and Claude usage widget\nCategories=Utility;\nTerminal=false\n'
        printf 'TryExec=%s\nExec="%s"\n' "$directory/BarTab" "$directory/BarTab"
        [ ! -f "$directory/bartab.png" ] || printf 'Icon=%s\n' "$directory/bartab.png"
    } >"$applications/bartab.desktop"
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$applications" >/dev/null 2>&1 || true
    fi

    # The X11 and font libraries come from the system.
    missing=$(ldd "$directory/BarTab" 2>/dev/null | awk '/not found/ { print $1 }' | tr '\n' ' ')
    if [ -n "$missing" ]; then
        say "BarTab is installed in $directory, but it needs libraries this system lacks: $missing"
        say "On Debian or Ubuntu: sudo apt install libx11-6 libxext6 libxrandr2 libxinerama1 libxcursor1 libxi6 libgl1 libfontconfig1"
        say "On Fedora or RHEL:   sudo dnf install libX11 libXext libXrandr libXinerama libXcursor libXi mesa-libGL fontconfig"
        say "Then run: bartab --start-at-login; bartab &"
        exit 1
    fi

    if flag "$no_startup"; then
        run_bartab --no-start-at-login || true
    elif ! run_bartab --start-at-login; then
        say "Could not set BarTab to start at login; right-click the widget to set it."
    fi

    if ! flag "$no_launch"; then
        if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
            # exec, so no shell stays behind waiting on it, and no stdin:
            # under `curl | bash` that is this script.
            (cd "$directory" && exec nohup "$directory/BarTab" </dev/null >/dev/null 2>&1) &
        else
            say "No graphical session here, so BarTab was not started."
        fi
    fi

    say "BarTab is installed in $directory."
    flag "$no_startup" || say "It starts when you log in; right-click the widget to change that."
    case ":$PATH:" in
    *":$bin:"*) ;;
    *) say "Add $bin to your PATH to run it as 'bartab'." ;;
    esac
    if [ -f "$directory/install.sh" ]; then
        if [ "$directory" = "$default_directory" ]; then
            say "To uninstall, run: $directory/install.sh --uninstall"
        else
            say "To uninstall, run: $directory/install.sh --uninstall --dir '$directory'"
        fi
    else
        say "To uninstall, run this installer again with --uninstall."
    fi
    printf '%s\n' "$others" | while IFS= read -r other; do
        [ -z "$other" ] || say "Another copy of BarTab is in $other. It was stopped and no longer starts at login; delete it if you don't need it."
    done
}

main() {
    uninstall=${BARTAB_UNINSTALL:-}
    no_startup=${BARTAB_NO_START_AT_LOGIN:-}
    no_launch=${BARTAB_NO_LAUNCH:-}
    version=${BARTAB_VERSION:-}
    directory=${BARTAB_INSTALL_DIR:-}
    while [ $# -gt 0 ]; do
        case "$1" in
        --uninstall) uninstall=1 ;;
        --no-start-at-login) no_startup=1 ;;
        --no-launch) no_launch=1 ;;
        --version)
            [ $# -gt 1 ] || fail "--version needs a version number."
            version=$2
            shift
            ;;
        --version=*) version=${1#--version=} ;;
        --dir)
            [ $# -gt 1 ] || fail "--dir needs a folder."
            directory=$2
            shift
            ;;
        --dir=*) directory=${1#--dir=} ;;
        -h | --help)
            sed -n '2,15s/^# \{0,1\}//p' "$0" 2>/dev/null || true
            return 0
            ;;
        *) fail "Unknown option: $1" ;;
        esac
        shift
    done

    [ -n "${HOME:-}" ] || fail "HOME is not set."
    data=${XDG_DATA_HOME:-$HOME/.local/share}
    config=${XDG_CONFIG_HOME:-$HOME/.config}
    default_directory=$data/BarTab
    directory=${directory:-$default_directory}
    case "$directory" in /*) ;; *) directory=$PWD/$directory ;; esac
    directory=${directory%/}
    bin=$HOME/.local/bin
    applications=$data/applications
    if [ -n "${BARTAB_DOWNLOAD_BASE:-}" ]; then
        base=${BARTAB_DOWNLOAD_BASE%/}
    elif [ -n "$version" ]; then
        base=$repository/releases/download/v${version#v}
    else
        base=$repository/releases/latest/download
    fi

    if flag "$uninstall"; then
        uninstall
    else
        install
    fi
}

main "$@"
