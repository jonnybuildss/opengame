#!/bin/bash
# Sign only a trusted release build on a fresh, hosted macOS runner.
set +x
set -euo pipefail
umask 077
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
export -n MACOS_CERTIFICATE_P12_BASE64 MACOS_CERTIFICATE_PASSWORD APPLE_API_KEY_BASE64
export -n APPLE_API_KEY_ID APPLE_API_ISSUER_ID APPLE_TEAM_ID

fail() { printf 'macOS release: %s\n' "$*" >&2; exit 1; }
[[ $# == 3 ]] || fail 'Usage: sign-macos.sh OpenGame.app output.zip X.Y.Z'
app=$1
output=$2
version=$3
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail 'Invalid release version'
[[ ! -e $output && ! -L $output ]] || fail 'Output already exists'
[[ -d $app && ! -L $app && ${app##*/} == OpenGame.app ]] || fail 'Expected OpenGame.app'
links=$(find "$app" -type l -print -quit)
[[ -z $links ]] || fail 'Unexpected symlink in app'
plist="$app/Contents/Info.plist"
check_field() {
    [[ $(plutil -extract "$1" raw -expect string "$plist") == "$2" ]] || fail "Unexpected $1"
}
check_field CFBundleIdentifier io.github.jonnybuildss.opengame
check_field CFBundleExecutable opengame
check_field CFBundleShortVersionString "$version"
check_field CFBundleVersion "$version"
plutil -replace LSMinimumSystemVersion -string 11.0 "$plist"
for arch in arm64 x86_64; do
    lipo "$app/Contents/MacOS/opengame" -verify_arch "$arch" || fail "Missing $arch build"
done

: "${MACOS_CERTIFICATE_P12_BASE64:?}" "${MACOS_CERTIFICATE_PASSWORD:?}"
: "${APPLE_API_KEY_BASE64:?}" "${APPLE_API_KEY_ID:?}" "${APPLE_API_ISSUER_ID:?}"
[[ ${APPLE_TEAM_ID:?} =~ ^[A-Z0-9]{10}$ ]] || fail 'Invalid Apple team ID'

work=$(mktemp -d "${RUNNER_TEMP:?}/opengame-sign.XXXXXXXX")
keychain="$work/signing.keychain-db"
cleanup() {
    if [[ -f $keychain ]]; then
        security delete-keychain "$keychain" || true
    fi
    rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

# Limit access to the imported private key to codesign and discard it promptly.
password=$(openssl rand -hex 32)
# codesign also uses the user search list when it builds the certificate chain.
search=("$keychain")
while IFS= read -r existing; do
    [[ -z $existing ]] || search+=("$existing")
done < <(security list-keychains -d user | sed -E 's/^[[:space:]]*"//; s/"$//')
security create-keychain -p "$password" "$keychain"
security list-keychains -d user -s "${search[@]}"
security set-keychain-settings -lut 3600 "$keychain"
security unlock-keychain -p "$password" "$keychain"
printf '%s' "$MACOS_CERTIFICATE_P12_BASE64" | base64 -D > "$work/signing.p12"
security import "$work/signing.p12" -f pkcs12 -k "$keychain" -P "$MACOS_CERTIFICATE_PASSWORD" \
    -x -T /usr/bin/codesign
rm "$work/signing.p12"
security set-key-partition-list -S apple-tool:,apple: -s -k "$password" "$keychain" >/dev/null
unset password MACOS_CERTIFICATE_PASSWORD MACOS_CERTIFICATE_P12_BASE64
identity=$(security find-identity -v -p codesigning "$keychain" |
    awk -v team="$APPLE_TEAM_ID" '/"Developer ID Application: / && index($0, "(" team ")\"") {print $2}')
[[ $identity =~ ^[[:xdigit:]]{40}$ ]] || fail 'Expected one Developer ID Application identity for this team'
codesign --force --sign "$identity" --timestamp --options runtime "$app"
security delete-keychain "$keychain"
codesign --verify --deep --strict --all-architectures "$app"

# Apple issues tickets for the app inside the ZIP. Only ship the stapled copy.
ditto -c -k --keepParent "$app" "$work/submit.zip"
printf '%s' "$APPLE_API_KEY_BASE64" | base64 -D > "$work/AuthKey.p8"
unset APPLE_API_KEY_BASE64
xcrun notarytool submit "$work/submit.zip" --key "$work/AuthKey.p8" \
    --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" \
    --wait --output-format json | tee "$work/result.json"
rm "$work/AuthKey.p8"
[[ $(plutil -extract status raw "$work/result.json") == Accepted ]] || fail 'Notarization failed'
xcrun stapler staple "$app"
ditto -c -k --keepParent "$app" "$work/release.zip"
ditto -x -k "$work/release.zip" "$work/check"
verified="$work/check/OpenGame.app"
codesign --verify --deep --strict --all-architectures "$verified"
xcrun stapler validate "$verified"
spctl --assess --type execute --verbose=2 "$verified"
syspolicy_check distribution "$verified"
mkdir -p "$(dirname "$output")"
mv "$work/release.zip" "$output"
