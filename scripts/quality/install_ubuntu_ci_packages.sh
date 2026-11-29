#!/usr/bin/env bash
set -euo pipefail

# Hosted Ubuntu runners also configure third-party repositories. The CI
# dependencies below come from Ubuntu, so restrict both APT operations to it.
ubuntu_sources=/etc/apt/sources.list.d/ubuntu.sources
if [[ ! -s "$ubuntu_sources" ]]; then
  ubuntu_sources=/etc/apt/sources.list
fi

apt_options=(
  -o "Dir::Etc::sourcelist=$ubuntu_sources"
  -o Dir::Etc::sourceparts=-
  -o Acquire::Retries=2
  -o Acquire::http::Timeout=20
  -o Acquire::https::Timeout=20
)
sudo apt-get "${apt_options[@]}" update
sudo apt-get "${apt_options[@]}" install -y "$@"
