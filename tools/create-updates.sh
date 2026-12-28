#!/bin/bash
# Use only the final downloads from this release. Never run the downloaded binaries.
set +x
set -euo pipefail
umask 077
export -n DESKTOP_UPDATE_KEY_BASE64

fail() { printf 'Desktop updates: %s\n' "$*" >&2; exit 1; }
[[ $# == 4 ]] || fail 'Usage: create-updates.sh og-release downloads output X.Y.Z'
tool=$1
downloads=$2
output=$3
version=$4
public_key="$(dirname "$0")/desktop-update.pub"
[[ -x $tool && -s $public_key ]] || fail 'Missing release tool or public key'
[[ ! -e $output && ! -L $output ]] || fail 'Output already exists'
: "${DESKTOP_UPDATE_KEY_BASE64:?Missing desktop update signing key}"

work=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/opengame-updates.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
case "$(cd "$work" && pwd -P)/" in
    "$(cd "${GITHUB_WORKSPACE:-.}" && pwd -P)/"*) fail 'Signing key must stay outside the checkout' ;;
esac

mkdir "$work/windows" "$work/linux" "$work/macos"
cp "$downloads/windows/opengame.exe" "$work/windows/"
tar -xOzf "$downloads/OpenGame-linux.tar.gz" opengame > "$work/linux/opengame"
# Preserve the complete signed app, including its notarization ticket. Exclude ZIP metadata.
unzip -q "$downloads/OpenGame-macos.zip" 'OpenGame.app/*' -d "$work/macos"
contents="$work/macos/OpenGame.app/Contents"
[[ -s $contents/_CodeSignature/CodeResources && -s $contents/CodeResources ]] ||
    fail 'Expected a signed, stapled macOS app'

printf '%s' "$DESKTOP_UPDATE_KEY_BASE64" | base64 --decode > "$work/signing.key"
unset DESKTOP_UPDATE_KEY_BASE64
# Players on any earlier version must be able to update, even after a change to the
# network protocol or save format. The game copies a world before converting it.
create_update() {
    local platform=$1 source=$2 executable=$3
    "$tool" create --source "$work/$source" --out "$work/updates" --version "$version" \
        --platform "$platform" --executable "$executable" --key "$work/signing.key" \
        --upgrade-protocol 1:65535 --migration backup
}
create_update windows-x86_64 windows opengame.exe
create_update linux-x86_64 linux opengame
create_update macos-aarch64 macos OpenGame.app/Contents/MacOS/opengame
create_update macos-x86_64 macos OpenGame.app/Contents/MacOS/opengame
rm "$work/signing.key"

# Both Mac manifests reference the same content-addressed files. Verify the final set.
for manifest in "$work"/updates/opengame-*.manifest; do
    "$tool" verify --manifest "$manifest" --key "$public_key" --dist "$work/updates"
done
mv "$work/updates" "$output"
