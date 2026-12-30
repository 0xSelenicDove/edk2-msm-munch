#!/bin/bash
# Zip the Windows drivers that belong in every release.
# Usage: package-drivers.sh BUILDS OUTPUT   make OUTPUT/<driver>-arm64.zip from BUILDS/<driver>-arm64/
#        package-drivers.sh --check DIR     check that DIR holds the ZIP of every driver
# Drivers that need Qualcomm's files are not here: they must not be redistributed.
set -euo pipefail

# driver:binary
drivers="munchfts:munchfts.sys munchuart:munchuart.sys munchnfc:munchnfc.dll"

fail() { echo "::error::$1" >&2; exit 1; }

[ $# -eq 2 ] || fail "Usage: package-drivers.sh BUILDS OUTPUT | --check DIR"

if [ "$1" = --check ]; then
	for entry in $drivers; do
		[ -s "$2/${entry%%:*}-arm64.zip" ] || fail "${entry%%:*}-arm64.zip is missing"
	done
	exit
fi

mkdir -p "$2"
output="$(cd "$2" && pwd)"
for entry in $drivers; do
	name="${entry%%:*}"
	files=("${entry#*:}" "$name.inf" "$name.cat" "$name-test.cer")
	for file in "${files[@]}"; do
		[ -s "$1/$name-arm64/$file" ] || fail "The $name build has no $file"
	done
	[ ! -e "$output/$name-arm64.zip" ] || fail "$name-arm64.zip already exists"
	(cd "$1/$name-arm64" && zip -q -X "$output/$name-arm64.zip" "${files[@]}")
done
