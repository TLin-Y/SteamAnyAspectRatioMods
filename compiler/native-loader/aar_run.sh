#!/bin/bash
dir="$(cd "$(dirname "$0")" && pwd)"
if [ "$(uname)" = Darwin ]; then
    DYLD_INSERT_LIBRARIES="$dir/aar_preload.dylib${DYLD_INSERT_LIBRARIES:+:$DYLD_INSERT_LIBRARIES}" exec "$@"
fi
args=("$@")
last=-1
for i in "${!args[@]}"; do
    [ "${args[$i]}" = "--" ] && last=$i
done
exec "${args[@]:0:last+1}" /bin/sh -c 'LD_PRELOAD="$0${LD_PRELOAD:+:$LD_PRELOAD}" exec "$@"' "$dir/aar_preload.so" "${args[@]:last+1}"
