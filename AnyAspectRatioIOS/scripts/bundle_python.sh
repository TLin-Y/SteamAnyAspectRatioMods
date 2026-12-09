#!/bin/sh
# Xcode build phase: the Python standard library, the plugin code and the CA bundle go into the app.
set -e
REPO="$PROJECT_DIR/.."
APP="$CODESIGNING_FOLDER_PATH/app"
export EXPANDED_CODE_SIGN_IDENTITY="${EXPANDED_CODE_SIGN_IDENTITY:--}"

mkdir -p "$APP"
rsync -a --delete "$PROJECT_DIR/python/" "$APP/" --exclude __pycache__ --exclude tests --exclude AnyAspectRatioDecky --exclude AnyAspectRatioDesktop
mkdir -p "$APP/AnyAspectRatioDecky" "$APP/AnyAspectRatioDesktop"
rsync -a --delete "$REPO/AnyAspectRatioDecky/" "$APP/AnyAspectRatioDecky/" \
    --exclude 'node_modules/' --exclude 'test/' --exclude 'scripts/' --exclude 'dist/' --exclude 'src/' --exclude '__pycache__/' \
    --include '*/' --include '*.py' --include 'catalog.json' --include 'plugin.json' --exclude '*' \
    --prune-empty-dirs
rsync -a --delete "$REPO/AnyAspectRatioDesktop/" "$APP/AnyAspectRatioDesktop/" \
    --include 'backend.py' --include 'launch_setup.py' --include 'system_info.py' --exclude '*'
cp "$PROJECT_DIR/vendor/cacert.pem" "$CODESIGNING_FOLDER_PATH/cacert.pem"

. "$PROJECT_DIR/vendor/Python.xcframework/build/utils.sh"
install_python vendor/Python.xcframework
for unused in test idlelib tkinter turtledemo ensurepip lib2to3; do
    rm -rf "$CODESIGNING_FOLDER_PATH"/python/lib/python3.*/"$unused"
done

WEB="$REPO/AnyAspectRatioDesktop/web"
if [ ! -f "$WEB/dist/app.js" ]; then
    echo "error: build the page first: cd AnyAspectRatioDesktop/web && npm ci && node build.mjs" >&2
    exit 1
fi
mkdir -p "$CODESIGNING_FOLDER_PATH/web/dist"
cp "$WEB/index.html" "$WEB/styles.css" "$CODESIGNING_FOLDER_PATH/web/"
cp "$WEB/dist/app.js" "$CODESIGNING_FOLDER_PATH/web/dist/"
