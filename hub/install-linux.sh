#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
NODE_BIN="$(command -v node || true)"
if [[ -z "$NODE_BIN" ]]; then
  echo "Node.js 18+ не найден. Установите Node.js и повторите." >&2
  exit 1
fi

CONFIG_DIR="${LAMP_HUB_CONFIG:-/var/lib/lamp-v3}"
USER_NAME="${LAMP_HUB_USER:-$USER}"
SERVICE_PATH="/etc/systemd/system/lamp-v3-hub.service"

sudo mkdir -p "$CONFIG_DIR"
sudo chown "$USER_NAME:$USER_NAME" "$CONFIG_DIR"
sudo chmod 700 "$CONFIG_DIR"

sudo tee "$SERVICE_PATH" >/dev/null <<EOF
[Unit]
Description=Lamp v3 Controlling Hub
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User=${USER_NAME}
WorkingDirectory=${REPO_DIR}
ExecStart=${NODE_BIN} ${REPO_DIR}/hub/server.mjs
Restart=always
RestartSec=2
Environment=LAMP_HUB_PORT=${LAMP_HUB_PORT:-8766}
Environment=LAMP_HUB_CONFIG=${CONFIG_DIR}
NoNewPrivileges=true

[Install]
WantedBy=multi-user.target
EOF

sudo systemctl daemon-reload
sudo systemctl enable --now lamp-v3-hub.service
echo "Сервис lamp-v3-hub запущен. Токен пульта: ${CONFIG_DIR}/hub-token"
