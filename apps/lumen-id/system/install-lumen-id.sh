#!/usr/bin/env sh
# Idempotent root installer for Lumen ID (daemon, CLI, PAM module, ONNX models, systemd socket, polkit, greetd PAM).
# Usage: sudo ./install-lumen-id.sh [BUILD_DIR] [MODEL_SRC_DIR]
set -eu

if [ "$(id -u)" -ne 0 ]; then
    echo "install-lumen-id.sh: must be run as root" >&2
    exit 1
fi

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
APP_DIR="$(CDPATH= cd -- "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${1:-${APP_DIR}/build}"
MODEL_SRC="${2:-/home/naen/.cache/lumen-id-models}"

for bin in lumen-idd lumen-id pam_lumen_id.so; do
    if [ ! -f "${BUILD_DIR}/${bin}" ]; then
        echo "install-lumen-id.sh: missing build artifact ${BUILD_DIR}/${bin}" >&2
        exit 1
    fi
done

for model in face_detection_yunet_2023mar.onnx face_recognition_sface_2021dec.onnx; do
    if [ ! -f "${MODEL_SRC}/${model}" ]; then
        echo "install-lumen-id.sh: missing ONNX model ${MODEL_SRC}/${model}" >&2
        exit 1
    fi
done

# 1. Install binaries & PAM module atomically
install -d -m 0755 -o root -g root /usr/local/bin /usr/lib/security /usr/share/lumen-id/models
install -d -m 0755 -o root -g root /var/lib/lumen-id
install -d -m 0700 -o root -g root /var/lib/lumen-id/users

install -m 0755 -o root -g root "${BUILD_DIR}/lumen-idd" /usr/local/bin/lumen-idd.new
mv -f /usr/local/bin/lumen-idd.new /usr/local/bin/lumen-idd

install -m 0755 -o root -g root "${BUILD_DIR}/lumen-id" /usr/local/bin/lumen-id.new
mv -f /usr/local/bin/lumen-id.new /usr/local/bin/lumen-id

install -m 0755 -o root -g root "${BUILD_DIR}/pam_lumen_id.so" /usr/lib/security/pam_lumen_id.so.new
mv -f /usr/lib/security/pam_lumen_id.so.new /usr/lib/security/pam_lumen_id.so

# 2. Install ONNX models
for model in face_detection_yunet_2023mar.onnx face_recognition_sface_2021dec.onnx; do
    install -m 0644 -o root -g root "${MODEL_SRC}/${model}" "/usr/share/lumen-id/models/${model}.new"
    mv -f "/usr/share/lumen-id/models/${model}.new" "/usr/share/lumen-id/models/${model}"
done

# 3. Install Polkit policy & systemd socket-activated units
install -d -m 0755 -o root -g root /usr/share/polkit-1/actions /etc/systemd/system
install -m 0644 -o root -g root "${SCRIPT_DIR}/org.lumen.id.policy" /usr/share/polkit-1/actions/org.lumen.id.policy
install -m 0644 -o root -g root "${SCRIPT_DIR}/lumen-idd.socket" /etc/systemd/system/lumen-idd.socket
install -m 0644 -o root -g root "${SCRIPT_DIR}/lumen-idd.service" /etc/systemd/system/lumen-idd.service

# 4. Configure /etc/pam.d/greetd idempotently with backup
if [ -f /etc/pam.d/greetd ]; then
    if [ ! -e /etc/pam.d/greetd.before-lumen-id ]; then
        cp -a /etc/pam.d/greetd /etc/pam.d/greetd.before-lumen-id
    fi
    if ! grep -q 'pam_lumen_id\.so' /etc/pam.d/greetd; then
        awk '
            !inserted && /^auth[[:space:]]+include[[:space:]]+system-local-login/ {
                print "auth       required     pam_faillock.so preauth"
                print "auth       sufficient   pam_lumen_id.so"
                inserted = 1
            }
            { print }
        ' /etc/pam.d/greetd > /etc/pam.d/greetd.new
        chmod 0644 /etc/pam.d/greetd.new
        chown root:root /etc/pam.d/greetd.new
        mv -f /etc/pam.d/greetd.new /etc/pam.d/greetd
    fi
fi

# 5. Reload systemd and enable socket (stop any running daemon so new binary starts on next request)
systemctl daemon-reload
systemctl stop lumen-idd.service 2>/dev/null || true
systemctl enable --now lumen-idd.socket

echo "Lumen ID installed and lumen-idd.socket enabled."
