#!/bin/sh
# Each check is a condition in single quotes that check() evaluates later.
# shellcheck disable=SC2016,SC2034
# Runs install.sh against this build's files, packaged as a release, then
# uninstalls, in a scratch HOME. Stops any BarTab the current user is running.
#   tests/install_test.sh [bin folder]
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
bin=$(cd "${1:-$root/bin}" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
failures=0
check() {
    if ! eval "$1"; then
        echo "FAILED: $2"
        failures=$((failures + 1))
    fi
}

# The release's layout: a tarball holding one folder, and the script beside it.
package=$work/BarTab-linux-x64
mkdir -p "$work/release" "$package"
cp "$bin/BarTab" "$bin/BarTabDashboard" "$root/assets/bartab.png" "$package"
cp -R "$bin/licenses" "$package"
tar -czf "$work/release/BarTab-linux-x64.tar.gz" -C "$work" BarTab-linux-x64
cp "$root/install.sh" "$work/release"

export HOME="$work/home"
unset XDG_CONFIG_HOME XDG_DATA_HOME BARTAB_INSTALL_DIR
export BARTAB_DOWNLOAD_BASE="$work/release" BARTAB_NO_LAUNCH=1
mkdir -p "$HOME"
directory=$HOME/.local/share/BarTab
autostart=$HOME/.config/autostart/BarTab.desktop

# The documented one-liner pipes the script into a shell.
sh <"$root/install.sh"
check '[ -x "$directory/BarTab" ] && [ -x "$directory/BarTabDashboard" ]' "the executables are installed"
check '[ -d "$directory/licenses" ] && [ -f "$directory/bartab.png" ]' "the licenses and icon are installed"
check '[ "$(readlink "$HOME/.local/bin/bartab")" = "$directory/BarTab" ]' "bartab is linked into ~/.local/bin"
check 'grep -q "^Exec=\"$directory/BarTab\"$" "$HOME/.local/share/applications/bartab.desktop"' "the menu entry starts it"
check 'grep -q "^Exec=\"$directory/BarTab\"$" "$autostart"' "it starts at login from the install folder"
check '[ -x "$directory/install.sh" ]' "a copy of the installer is kept for uninstalling"

# Older copies elsewhere: an unpacked release that is running and starts at
# login, and a UsageTracker that still starts at login. The install stops them
# and takes over their autostart entries; their files stay.
old="$work/old copy"
older="$work/UsageTracker"
mkdir -p "$old" "$older"
# A stand-in that runs until stopped, under BarTab's process name, started in
# a subshell so the test shell is not its parent.
cp "$(command -v sleep)" "$old/BarTab"
cp "$bin/BarTab" "$older/UsageTracker"
(
    "$old/BarTab" 60 </dev/null >/dev/null 2>&1 &
    echo $! >"$work/stand-in.pid"
)
printf '[Desktop Entry]\nExec="%s"\n' "$old/BarTab" >"$autostart"
printf '[Desktop Entry]\nExec="%s"\n' "$older/UsageTracker" >"$HOME/.config/autostart/UsageTracker.desktop"
output=$(sh <"$root/install.sh")
stand_in=$(cat "$work/stand-in.pid")
check '! kill -0 "$stand_in" 2>/dev/null || grep -q "^[0-9]* (.*) Z" "/proc/$stand_in/stat"' "a running older copy is stopped"
check 'grep -q "^Exec=\"$directory/BarTab\"$" "$autostart"' "the autostart entry moves to the new install"
check '[ ! -e "$HOME/.config/autostart/UsageTracker.desktop" ]' "the UsageTracker autostart entry is removed"
check 'printf "%s" "$output" | grep -qF "$old." && printf "%s" "$output" | grep -qF "$older."' "the older copies are reported"
check '[ -f "$old/BarTab" ] && [ -f "$older/UsageTracker" ]' "their files stay"

# Again over the top, with start at login off.
sh -s -- --no-start-at-login <"$root/install.sh"
check '[ -x "$directory/BarTab" ]' "reinstalling keeps BarTab"
check '[ ! -e "$autostart" ]' "--no-start-at-login removes the login entry"

# The kept copy uninstalls without the environment the install had.
"$directory/BarTab" --start-at-login
env -u BARTAB_DOWNLOAD_BASE "$directory/install.sh" --uninstall
check '[ ! -e "$directory" ]' "the install folder is removed"
check '[ ! -e "$autostart" ]' "the login entry is removed"
check '[ ! -L "$HOME/.local/bin/bartab" ] && [ ! -L "$HOME/.local/bin/bartab-dashboard" ]' "the links are removed"
check '[ ! -e "$HOME/.local/share/applications/bartab.desktop" ]' "the menu entry is removed"

# A folder of your own, which the kept copy removes when told where it is.
custom="$work/custom folder"
sh -s -- --dir "$custom" <"$root/install.sh"
check '[ -x "$custom/BarTab" ] && grep -q "$custom/BarTab" "$autostart"' "--dir installs there"
env -u BARTAB_DOWNLOAD_BASE "$custom/install.sh" --uninstall --dir "$custom"
check '[ ! -e "$custom" ] && [ ! -e "$autostart" ]' "--dir uninstalls from there"

if [ "$failures" -gt 0 ]; then
    echo "Install test failed"
    exit 1
fi
echo "Installs, reinstalls and uninstalls from a release layout"
