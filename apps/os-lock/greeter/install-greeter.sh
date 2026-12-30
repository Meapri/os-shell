#!/usr/bin/env sh
# Idempotent root installer for os-lock: the boot lock (greetd [initial_session], Hyprland --locked-cmd) and the
# native greetd greeter that comes after logging out.
# Usage: sudo ./install-greeter.sh [/path/to/os-lock]
# Does NOT restart greetd; changes take effect on next boot or manual service restart.
set -eu

if [ "$(id -u)" -ne 0 ]; then
    echo "install-greeter.sh: must be run as root" >&2
    exit 1
fi

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
SCRIPTS="os-boot-session os-user-session os-lock-boot os-greeter-session os-greeter-run"
OS_LOCK_SRC="${1:-/home/naen/.local/bin/os-lock}"

if [ ! -f "${OS_LOCK_SRC}" ]; then
    echo "install-greeter.sh: os-lock binary not found at ${OS_LOCK_SRC}" >&2
    exit 1
fi

for f in ${SCRIPTS} hyprland.conf config.toml faillock-naen.conf os-lock-face.pam; do
    if [ ! -f "${SCRIPT_DIR}/${f}" ]; then
        echo "install-greeter.sh: missing required file ${SCRIPT_DIR}/${f}" >&2
        exit 1
    fi
done

# Atomic install of binaries and helper scripts into /usr/local/bin
install -d -m 0755 -o root -g root /usr/local/bin
install -m 0755 -o root -g root "${OS_LOCK_SRC}" /usr/local/bin/os-lock.new
mv -f /usr/local/bin/os-lock.new /usr/local/bin/os-lock
for f in ${SCRIPTS}; do
    install -m 0755 -o root -g root "${SCRIPT_DIR}/${f}" "/usr/local/bin/${f}.new"
    mv -f "/usr/local/bin/${f}.new" "/usr/local/bin/${f}"
done

# pam_faillock counts at the boot lock, too, and a locked account stays closed to faces
install -d -m 0755 -o root -g root /etc/tmpfiles.d
install -m 0644 -o root -g root "${SCRIPT_DIR}/faillock-naen.conf" /etc/tmpfiles.d/faillock-naen.conf
systemd-tmpfiles --create /etc/tmpfiles.d/faillock-naen.conf
install -m 0644 -o root -g root "${SCRIPT_DIR}/os-lock-face.pam" /etc/pam.d/os-lock-face.new
mv -f /etc/pam.d/os-lock-face.new /etc/pam.d/os-lock-face

# Route greetd daemon stderr to journald rather than tty1
install -d -m 0755 -o root -g root /etc/systemd/system/greetd.service.d
cat > /etc/systemd/system/greetd.service.d/10-silent-tty.conf <<'EOF'
[Service]
StandardError=journal
EOF
chmod 0644 /etc/systemd/system/greetd.service.d/10-silent-tty.conf
systemctl daemon-reload 2>/dev/null || true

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

# Backup /etc/greetd/config.toml once, then sign in at boot into a locked session on vt = 1
install -d -m 0755 -o root -g root /etc/greetd
if [ -f /etc/greetd/config.toml ] && [ ! -e /etc/greetd/config.toml.before-os-greeter ]; then
    cp -a /etc/greetd/config.toml /etc/greetd/config.toml.before-os-greeter
fi
install -m 0644 -o root -g root "${SCRIPT_DIR}/config.toml" /etc/greetd/config.toml.new
mv -f /etc/greetd/config.toml.new /etc/greetd/config.toml

# Verify permissions and shared libraries as user greeter
for f in os-lock ${SCRIPTS}; do
    sudo -u greeter test -x "/usr/local/bin/${f}"
done
sudo -u greeter test -r /etc/os-greeter/hyprland.conf
sudo -u greeter test -r /var/lib/os-greeter/theme

LDD_OUT="$(sudo -u greeter ldd /usr/local/bin/os-lock)"
if printf '%s\n' "${LDD_OUT}" | grep -q 'not found'; then
    echo "install-greeter.sh: missing shared libraries for /usr/local/bin/os-lock:" >&2
    printf '%s\n' "${LDD_OUT}" | grep 'not found' >&2
    exit 1
fi

echo "os-lock boot lock and greeter installed and verified (greetd was NOT restarted)."
