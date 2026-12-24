#!/usr/bin/env bash

set -euo pipefail

build_root="$1"
stage_root="$(mktemp -d)"
trap 'rm -rf "$stage_root"' EXIT

cmake --install "$build_root" --prefix "$stage_root"

daemon="$stage_root/libexec/nukleus/nukleusd"
manager="$stage_root/bin/nukleus-manager"
web="$stage_root/libexec/nukleus/nukleus-web"

[[ -x "$daemon" ]]
[[ -x "$stage_root/bin/nukleusctl" ]]
[[ -x "$web" ]]
# The graphical manager is optional in a build; what is built is installed.
if [[ -e "$build_root/src/nukleus-manager" ]]; then [[ -x "$manager" ]]; fi
