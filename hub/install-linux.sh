#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
if ! command -v node >/dev/null 2>&1 || ! command -v git >/dev/null 2>&1; then
  if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y nodejs git
  else
    echo "Установите Node.js 18+ и Git, затем повторите." >&2
    exit 1
  fi
fi
NODE_BIN="$(command -v node || true)"
if [[ -z "$NODE_BIN" ]] || ! node -e 'process.exit(Number(process.versions.node.split(".")[0]) >= 18 ? 0 : 1)'; then
  echo "Нужен Node.js 18 или новее." >&2
  exit 1
fi

USER_NAME="${LAMP_HUB_USER:-$USER}"
if ! command -v avahi-publish >/dev/null 2>&1 \
    || ! command -v bluetoothctl >/dev/null 2>&1 \
    || ! python3 -c 'import dbus; import gi; import serial; import esptool' >/dev/null 2>&1; then
  if command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y avahi-daemon avahi-utils bluetooth bluez python3-dbus python3-gi python3-serial esptool
  else
    echo "Установите Avahi, BlueZ, python3-dbus, python3-gi, python3-serial и esptool." >&2
    exit 1
  fi
fi
if getent group dialout >/dev/null 2>&1; then
  sudo usermod -a -G dialout "$USER_NAME"
fi
if getent group bluetooth >/dev/null 2>&1; then
  sudo usermod -a -G bluetooth "$USER_NAME"
fi
sudo systemctl enable --now avahi-daemon bluetooth

CONFIG_DIR="${LAMP_HUB_CONFIG:-/var/lib/lamp-v3}"
SERVICE_PATH="/etc/systemd/system/lamp-v3-hub.service"

sudo mkdir -p "$CONFIG_DIR"
sudo chown "$USER_NAME:$USER_NAME" "$CONFIG_DIR"
sudo chmod 700 "$CONFIG_DIR"

if [[ -n "${LAMP_GITHUB_TOKEN:-}" ]]; then
  printf 'GH_TOKEN=%s\n' "$LAMP_GITHUB_TOKEN" | sudo tee "$CONFIG_DIR/github.env" >/dev/null
  sudo chown "$USER_NAME:$USER_NAME" "$CONFIG_DIR/github.env"
  sudo chmod 600 "$CONFIG_DIR/github.env"
fi

sudo tee "$SERVICE_PATH" >/dev/null <<EOF
[Unit]
Description=Lamp v3 Controlling Hub
After=network-online.target bluetooth.service
Wants=network-online.target bluetooth.service

[Service]
Type=simple
User=${USER_NAME}
WorkingDirectory=${REPO_DIR}
ExecStart=${NODE_BIN} ${REPO_DIR}/hub/server.mjs
Restart=always
RestartSec=2
Environment=LAMP_HUB_PORT=${LAMP_HUB_PORT:-8766}
Environment=LAMP_HUB_CONFIG=${CONFIG_DIR}
Environment=LAMP_HUB_SELF_UPDATE=${LAMP_HUB_SELF_UPDATE:-1}
Environment=LAMP_GITHUB_RELEASE_REPO=${LAMP_GITHUB_RELEASE_REPO:-}
EnvironmentFile=-${CONFIG_DIR}/github.env
NoNewPrivileges=true

[Install]
WantedBy=multi-user.target
EOF

sudo tee /etc/systemd/system/lamp-v3-onboard.service >/dev/null <<EOF
[Unit]
Description=Lamp v3 automatic USB firmware and Wi-Fi setup
After=lamp-v3-hub.service
Wants=lamp-v3-hub.service

[Service]
Type=simple
User=${USER_NAME}
WorkingDirectory=${REPO_DIR}
ExecStart=/usr/bin/python3 ${REPO_DIR}/hub/onboard.py
Restart=on-failure
RestartSec=5
Environment=LAMP_HUB_CONFIG=${CONFIG_DIR}
Environment=LAMP_HUB_MANAGED_USB=$([[ -n "${LAMP_GITHUB_RELEASE_REPO:-}" ]] && echo 1 || echo 0)
NoNewPrivileges=true
UMask=0077

[Install]
WantedBy=multi-user.target
EOF

sudo systemctl daemon-reload
sudo systemctl enable lamp-v3-hub.service lamp-v3-onboard.service
sudo systemctl restart lamp-v3-hub.service
sudo systemctl restart lamp-v3-onboard.service
echo "Сервис lamp-v3-hub запущен. Токен пульта: ${CONFIG_DIR}/hub-token"
echo "Автонастройка USB: ${CONFIG_DIR}/onboarding.json и ${CONFIG_DIR}/usb-firmware/manifest.json"
