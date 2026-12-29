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

# Stored ZIP members let the game request a signed file or chunk directly by
# byte range. Only the build machine needs to understand ZIP headers.
mkdir "$work/updates/downloads" "$work/linux-package"
tar -xzf "$downloads/OpenGame-linux.tar.gz" -C "$work/linux-package" opengame LICENSE README.txt
(cd "$work/linux-package" && zip -X0q "$work/linux.zip" opengame LICENSE README.txt)
(cd "$work/macos" && zip -X0qr "$work/mac.zip" OpenGame.app)
bundle() {
    local source=$1 platform=$2 name=$3
    shift 3
    "$tool" bundle --source "$source" --key "$public_key" \
        --manifest "$work/updates/opengame-$platform.manifest" \
        --out "$work/updates/downloads/$name" "$@"
}
bundle "$work/windows/opengame.exe" windows-x86_64 opengame.exe
bundle "$work/linux.zip" linux-x86_64 OpenGame-linux.zip
bundle "$work/mac.zip" macos-aarch64 OpenGame-macos.zip \
    --second "$work/updates/opengame-macos-x86_64.manifest"
for archive in "$work"/updates/downloads/*.zip; do
    unzip -tqq "$archive"
done
mv "$work/updates" "$output"
