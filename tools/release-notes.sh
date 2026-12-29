#!/bin/bash
# Print the description of a GitHub release.
# Usage: release-notes.sh release|prerelease COMMIT [PREVIOUS_RELEASE_TAG]
# The status lists come from the README table as it was at COMMIT.
set -euo pipefail

kind="${1:?release or prerelease}"
commit="$(git rev-parse --verify "${2:?commit}^{commit}")"
previous="${3:-}"
repo="https://github.com/${GH_REPO:-0xSelenicDove/edk2-msm-munch}"
readme="$repo/blob/$commit/README.md"

# Subjects of the commits of one type, without the "fix(munch): " prefix.
changes() {
	git log --no-merges --format='%s (%h)' "$previous..$commit" |
		sed -nE "s/^($1)(\([^)]*\))?!?: //p" |
		awk '{ print "- " toupper(substr($0, 1, 1)) substr($0, 2) }'
}

section() { if [ -n "$2" ]; then printf '### %s\n%s\n\n' "$1" "$2"; fi; }

# Names of the README status rows that carry one of the given marks.
components() {
	git show "$commit:README.md" |
		awk -F ' *[|] *' -v marks="$1" '
			$2 ~ /^[*][*]/ && $3 ~ "^(" marks ")" {
				gsub(/[*]/, "", $2); list = list (list ? " · " : "") $2
			}
			END { print list }'
}

status_line() { if [ -n "$2" ]; then echo "- **$1:** $2"; fi; }

echo "UEFI firmware that runs Windows 11 ARM next to Android on the **POCO F4 / Redmi K40S** (\`munch\`)."
echo
if [ "$kind" = prerelease ]; then
	echo "> [!WARNING]"
	echo "> Automatic build of the newest code. It may not have been tested on a phone. For everyday use, take the [latest release]($repo/releases/latest)."
	echo
fi

if [ -n "$previous" ]; then
	echo "## What's new since $previous"
	echo
	features="$(changes feat)"
	fixes="$(changes 'fix|perf')"
	section "New" "$features"
	section "Fixed" "$fixes"
	if [ -z "$features$fixes" ]; then
		echo "No new features or fixes."
		echo
	fi
fi

cat <<NOTES
## What works

$(status_line "Works" "$(components '🟢')")
$(status_line "Being looked into" "$(components '🟡|🟠')")
$(status_line "Does not work" "$(components '🔴|⚪')")

[Touch]($readme#touchscreen-munchfts) and [Wi-Fi]($readme#wifi) need a driver installed in Windows. Details and known limits are in the [status table]($readme#-current-status-windows-11-arm-on-poco-f4).

## Install

Download \`uefi-installer-munch.zip\` below and follow the [install guide]($readme#-install). [woa-installer](https://github.com/0xSelenicDove/woa-installer) does the whole setup over USB.

- Back up \`boot_a\` first. UEFI goes into **slot B** only; Android stays in **slot A**.
- **Stuck?** Hold Power + Volume Down to enter fastboot, then run \`fastboot set_active a\` and \`fastboot reboot\` to return to Android.

Something not right? [Send a test report]($repo/issues/new?template=device-test-report.yml).

---
Built from $commit${previous:+ · [All changes since $previous]($repo/compare/$previous...$commit)}
NOTES
