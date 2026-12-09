#!/bin/bash
set -euo pipefail

cp /root/.local/share/kyber/module/vivoxsdk.dll /mnt/battlefront

WINEPREFIX=/root/.local/share/maxima/wine/prefix /home/kyber/wine/bin/wine64 winecfg

if [[ -f /mnt/battlefront/kyber_starwarsbattlefrontii.exe ]]; then
  game_exe=/mnt/battlefront/kyber_starwarsbattlefrontii.exe
else
  echo "The game in /mnt/battlefront has not been patched for KYBER." >&2
  echo "Run 'kyber_cli patch_game against it first." >&2
  exit 1
fi

export KYBER_BYPASS_DOCKER_I_REALLY_KNOW_WHAT_I_AM_DOING=1
echo "Starting KYBER Server named '${KYBER_SERVER_NAME:-unnamed}'"

args=(
  ./kyber_cli start_server
  --show-console
  --credentials="${MAXIMA_CREDENTIALS}"
  --token "${KYBER_TOKEN}"
  --game-path "${game_exe}"
  --verbose
)

args+=("$@")

if [[ "${MAXIMA_LOG_LEVEL:-}" == "debug" ]]; then
  args+=(--debug)
fi

exec "${args[@]}"
