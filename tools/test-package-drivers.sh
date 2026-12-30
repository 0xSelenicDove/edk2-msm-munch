#!/bin/bash
# Tests for package-drivers.sh and the driver list of release-notes.sh.
# Works in a new temporary folder, which it leaves behind.
set -euo pipefail
cd "$(dirname "$0")/.."
work="$(mktemp -d)"
fail() { echo "FAIL: $1" >&2; exit 1; }

make_builds() {
	for entry in munchfts:sys munchuart:sys munchnfc:dll munchbtprobe:sys; do
		name="${entry%%:*}"
		mkdir -p "$1/$name-arm64"
		for file in "$name.${entry#*:}" "$name.inf" "$name.cat" "$name-test.cer" extra.txt; do
			echo "$name" > "$1/$name-arm64/$file"
		done
	done
}

make_builds "$work/builds"
tools/package-drivers.sh "$work/builds" "$work/out"
[ "$(cd "$work/out" && echo *)" = "munchfts-arm64.zip munchnfc-arm64.zip munchuart-arm64.zip" ] || fail "wrong set of ZIPs"
[ "$(unzip -Z1 "$work/out/munchnfc-arm64.zip" | LC_ALL=C sort | xargs)" = "munchnfc-test.cer munchnfc.cat munchnfc.dll munchnfc.inf" ] || fail "wrong files in a ZIP"
tools/package-drivers.sh --check "$work/out" || fail "complete set refused"
if tools/package-drivers.sh "$work/builds" "$work/out" 2> /dev/null; then fail "existing ZIPs overwritten"; fi

tools/release-notes.sh prerelease HEAD "" "$work/out" > "$work/all.md"
for name in munchfts munchuart munchnfc; do
	grep -q "^- .*\`$name-arm64.zip\`" "$work/all.md" || fail "$name is not in the notes"
done

mkdir "$work/partial"
cp "$work/out/munchfts-arm64.zip" "$work/partial/"
if tools/package-drivers.sh --check "$work/partial" 2> /dev/null; then fail "missing ZIP accepted"; fi
tools/release-notes.sh prerelease HEAD "" "$work/partial" > "$work/partial.md"
if grep -q "munchnfc-arm64.zip" "$work/partial.md"; then fail "notes list a missing driver"; fi

make_builds "$work/broken"
: > "$work/broken/munchuart-arm64/munchuart.cat"
if tools/package-drivers.sh "$work/broken" "$work/out2" 2> /dev/null; then fail "build without a catalog accepted"; fi
echo "all passed"
