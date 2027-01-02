#!/bin/bash
dir="$(cd "$(dirname "$0")" && pwd)"
if [ "$(uname)" = Darwin ]; then
    export SDL_VIDEO_MAC_FULLSCREEN_SPACES="${SDL_VIDEO_MAC_FULLSCREEN_SPACES:-0}"
    steam="${DYLD_INSERT_LIBRARIES:-$STEAM_DYLD_INSERT_LIBRARIES}"
    app="${!#}"
    if [ -d "$app" ] && [ "${app%.app}" != "$app" ]; then
        set -- "${@:1:$#-1}" "$app/Contents/MacOS/$(defaults read "$app/Contents/Info" CFBundleExecutable)"
    fi
    preload="$dir/aar_preload.dylib${steam:+:$steam}"
    if [ "$(sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ] && file -b "$1" | grep -q arm64; then
        exec arch -arm64 -e DYLD_INSERT_LIBRARIES="$preload" "$@"
    fi
    DYLD_INSERT_LIBRARIES="$preload" exec "$@"
fi
args=("$@")
last=-1
for i in "${!args[@]}"; do
    [ "${args[$i]}" = "--" ] && last=$i
done
exec "${args[@]:0:last+1}" /bin/sh -c 'LD_LIBRARY_PATH="$0${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" LD_PRELOAD="aar_preload.so${LD_PRELOAD:+:$LD_PRELOAD}" exec "$@"' "$dir" "${args[@]:last+1}"
