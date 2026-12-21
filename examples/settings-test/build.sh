#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
out="$PWD/../../dist"
mkdir -p "$out"
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
"${LUA:-lua5.4}" test.lua
zip -qr "$stage/LuaLoader-SettingsTest.zip" Info.json Manifest.json luamod.json README.md Resources
unzip -tq "$stage/LuaLoader-SettingsTest.zip"
mv "$stage/LuaLoader-SettingsTest.zip" "$out/"
