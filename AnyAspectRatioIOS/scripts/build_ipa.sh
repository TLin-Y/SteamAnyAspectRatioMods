#!/bin/sh
# Builds build/AnyAspectRatio-iOS-<version>.ipa, unsigned: LiveContainer or the sideloading tool signs it.
set -eu
cd "$(dirname "$0")/.."

PYTHON_SUPPORT_TAG=3.14-b15
PYTHON_SUPPORT_FILE=Python-3.14-iOS-support.b15.tar.gz
mkdir -p vendor build
if [ ! -d vendor/Python.xcframework ]; then
    curl -fsSL "https://github.com/beeware/Python-Apple-support/releases/download/$PYTHON_SUPPORT_TAG/$PYTHON_SUPPORT_FILE" | tar -xz -C vendor
fi
# iOS has no CA bundle for OpenSSL; the app points SSL_CERT_FILE at this one.
[ -f vendor/cacert.pem ] || curl -fsSL -o vendor/cacert.pem https://curl.se/ca/cacert.pem

(cd ../AnyAspectRatioDesktop/web && { [ -d node_modules ] || npm ci; } && node build.mjs)

xcodegen generate
xcodebuild -project AnyAspectRatio.xcodeproj -scheme AnyAspectRatio -configuration Release -sdk iphoneos \
    -derivedDataPath build/dd CODE_SIGNING_ALLOWED=NO build

VERSION=$(sed -n 's/.*CFBundleShortVersionString: "\(.*\)"/\1/p' project.yml)
rm -rf build/Payload "build/AnyAspectRatio-iOS-$VERSION.ipa"
mkdir build/Payload
cp -R build/dd/Build/Products/Release-iphoneos/AnyAspectRatio.app build/Payload/
(cd build && zip -qry "AnyAspectRatio-iOS-$VERSION.ipa" Payload)
echo "built build/AnyAspectRatio-iOS-$VERSION.ipa"
