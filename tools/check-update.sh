#!/bin/bash
# Open an older copy of the game and check that it becomes the published version.
set -euo pipefail

if [[ $# != 3 || -e $3 ]]; then
    echo 'Usage: check-update.sh older-game X.Y.Z new-data-directory' >&2
    exit 2
fi
game=$1
version=$2
data=$3

"$game" --data-dir "$data" --no-audio --seconds 5

# The older copy starts the new one and ends before it would create an identity.
for ((i = 0; i < 60; i++)); do
    if [[ -s $data/identity.key ]] && compgen -G "$data/install/versions/$version-*/files" > /dev/null; then
        echo "Version $version was installed and started"
        exit 0
    fi
    sleep 1
done
echo "The older copy did not update to $version. Its files:" >&2
find "$data" >&2
exit 1
