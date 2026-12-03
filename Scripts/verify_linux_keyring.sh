#!/bin/sh
# Exercise actual libsecret using two disposable D-Bus sessions and a test-only keyring.
set -eu
test -f /.dockerenv
probe=$(realpath "$1")
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
export XDG_CONFIG_HOME="$scratch/config"
export XDG_CACHE_HOME="$scratch/cache"
export XDG_DATA_HOME="$scratch/data"
export XDG_RUNTIME_DIR="$scratch/runtime"
export UNDERCUT_KEYRING_FIXTURE=1
mkdir -m 700 "$XDG_CONFIG_HOME" "$XDG_CACHE_HOME" "$XDG_DATA_HOME" "$XDG_RUNTIME_DIR"
unset GNOME_KEYRING_CONTROL DBUS_SESSION_BUS_ADDRESS

for phase in store recover; do
    timeout 45 dbus-run-session -- sh -ec '
        printf %s "undercut-fixture-keyring" | timeout 12 gnome-keyring-daemon --unlock --components=secrets > /dev/null
        "$1" "$2"
    ' sh "$probe" "$phase"
done
DBUS_SESSION_BUS_ADDRESS="unix:path=$scratch/absent-bus" timeout 40 "$probe" unavailable
printf '%s\n' 'PASS native Linux keyring persistence, provider-scoped removal and unavailable service handling'
