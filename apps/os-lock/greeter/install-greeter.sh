#!/usr/bin/env sh
# Idempotent root installer for os-lock native greetd greeter.
# Usage: sudo ./install-greeter.sh [/path/to/os-lock]
# Does NOT restart greetd; changes take effect on next boot or manual service restart.
set -eu

if [ "$(id -u)" -ne 0 ]; then
    echo "install-greeter.sh: must be run as root" >&2
    exit 1
fi

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
OS_LOCK_SRC="${1:-/home/naen/.local/bin/os-lock}"

if [ ! -f "${OS_LOCK_SRC}" ]; then
    echo "install-greeter.sh: os-lock binary not found at ${OS_LOCK_SRC}" >&2
    exit 1
fi

for f in os-greeter-session os-greeter-run hyprland.conf; do
    if [ ! -f "${SCRIPT_DIR}/${f}" ]; then
        echo "install-greeter.sh: missing required file ${SCRIPT_DIR}/${f}" >&2
        exit 1
    fi
done

# Atomic install of binaries and helper scripts into /usr/local/bin
install -d -m 0755 -o root -g root /usr/local/bin
install -m 0755 -o root -g root "${OS_LOCK_SRC}" /usr/local/bin/os-lock.new
mv -f /usr/local/bin/os-lock.new /usr/local/bin/os-lock
install -m 0755 -o root -g root "${SCRIPT_DIR}/os-greeter-session" /usr/local/bin/os-greeter-session.new
mv -f /usr/local/bin/os-greeter-session.new /usr/local/bin/os-greeter-session
install -m 0755 -o root -g root "${SCRIPT_DIR}/os-greeter-run" /usr/local/bin/os-greeter-run.new
mv -f /usr/local/bin/os-greeter-run.new /usr/local/bin/os-greeter-run

# Locked-down Hyprland config
install -d -m 0755 -o root -g root /etc/os-greeter
install -m 0644 -o root -g root "${SCRIPT_DIR}/hyprland.conf" /etc/os-greeter/hyprland.conf

# Persistent state/cache for greeter (Vulkan pipeline cache + synced light/dark theme)
install -d -m 0755 -o greeter -g greeter /var/lib/os-greeter
install -d -m 0700 -o greeter -g greeter /var/lib/os-greeter/.cache

SEED_THEME="dark"
if [ -r /home/naen/.local/state/system-theme ]; then
    RAW_THEME="$(tr -d ' \t\r\n' < /home/naen/.local/state/system-theme 2>/dev/null || true)"
    if [ "${RAW_THEME}" = "light" ] || [ "${RAW_THEME}" = "dark" ]; then
        SEED_THEME="${RAW_THEME}"
    fi
fi
if [ ! -e /var/lib/os-greeter/theme ]; then
    printf '%s\n' "${SEED_THEME}" > /var/lib/os-greeter/theme
fi
chown naen:greeter /var/lib/os-greeter/theme
chmod 0644 /var/lib/os-greeter/theme

# Backup /etc/greetd/config.toml once, then configure os-greeter-session on vt = 1
install -d -m 0755 -o root -g root /etc/greetd
if [ -f /etc/greetd/config.toml ] && [ ! -e /etc/greetd/config.toml.before-os-greeter ]; then
    cp -a /etc/greetd/config.toml /etc/greetd/config.toml.before-os-greeter
fi
cat > /etc/greetd/config.toml.new <<'EOF'
[terminal]
vt = 1

[default_session]
command = "/usr/local/bin/os-greeter-session"
user = "greeter"
EOF
chmod 0644 /etc/greetd/config.toml.new
chown root:root /etc/greetd/config.toml.new
mv -f /etc/greetd/config.toml.new /etc/greetd/config.toml

# Verify permissions and shared libraries as user greeter
sudo -u greeter test -x /usr/local/bin/os-lock
sudo -u greeter test -x /usr/local/bin/os-greeter-session
sudo -u greeter test -x /usr/local/bin/os-greeter-run
sudo -u greeter test -r /etc/os-greeter/hyprland.conf
sudo -u greeter test -r /var/lib/os-greeter/theme

LDD_OUT="$(sudo -u greeter ldd /usr/local/bin/os-lock)"
if printf '%s\n' "${LDD_OUT}" | grep -q 'not found'; then
    echo "install-greeter.sh: missing shared libraries for /usr/local/bin/os-lock:" >&2
    printf '%s\n' "${LDD_OUT}" | grep 'not found' >&2
    exit 1
fi

echo "os-greeter installed and verified (greetd was NOT restarted)."
