#!/bin/bash
# Builds NamRig and installs it to ~/Applications.
#   ./build.sh          build and install
#   ./build.sh test     build and run the tests
set -euo pipefail
cd "$(dirname "$0")"

# Outside of iCloud Drive: thousands of build files should not be synchronised,
# and iCloud's file attributes break code signing.
BUILD="${NAMRIG_BUILD:-$HOME/Library/Caches/NamRig/build}"

for tool in cmake ninja; do
    command -v $tool >/dev/null || { echo "Missing $tool. Install it with: brew install cmake ninja"; exit 1; }
done

cmake -G Ninja -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release

if [ "${1:-}" = test ]; then
    ninja -C "$BUILD" NamRigTests NamRig
    exec ctest --test-dir "$BUILD" -j 4 --output-on-failure
fi

ninja -C "$BUILD" NamRig
APP="$BUILD/NamRig_artefacts/Release/NamRig.app"
codesign --force --sign - "$APP"
mkdir -p "$HOME/Applications"
rsync -a --delete "$APP/" "$HOME/Applications/NamRig.app/"

# Let macOS notice the new version (otherwise it keeps showing the old icon), and know
# only the installed copy, not the one in the build folder.
LSREGISTER=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
touch "$HOME/Applications/NamRig.app"
"$LSREGISTER" -u "$APP" || true
"$LSREGISTER" -f "$HOME/Applications/NamRig.app" || true
echo "Installed: $HOME/Applications/NamRig.app"
