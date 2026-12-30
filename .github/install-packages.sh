#!/usr/bin/env bash
set -euo pipefail

if [[ ${1:-} == --skip-update ]]; then
  shift
else
  # The runner's Chrome repository can fail apt-get update with a hash mismatch.
  sudo apt-get update || (sudo rm -f /etc/apt/sources.list.d/google-chrome.list && sudo apt-get update)
fi

if ! sudo timeout --kill-after=10s 150s apt-get -y --download-only install "$@"; then
  if [[ -f /etc/apt/apt-mirrors.txt ]]; then
    echo "::warning::Package download failed or was slow, retrying without the first mirror if available"
    sudo sed -i '1{$!d}' /etc/apt/apt-mirrors.txt
  fi
fi
sudo apt-get -y install "$@"
