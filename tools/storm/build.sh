#!/bin/sh
# build.sh NAME [LIBRARY_DIR] : a player for one version of the library, by
# default the one this folder belongs to. Add OLD=1 for versions up to a6d9b40.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
library=$(cd "${2:-$here/../..}" && pwd)
mkdir -p "$here/bin"
${CC:-cc} -std=gnu11 -g -O1 -Wall -Wextra -fno-omit-frame-pointer -fsanitize=address,undefined \
    -fno-sanitize-recover=all ${OLD:+-DOLD} "-I$library/include" "-DSOURCE=\"$library/src/opendplay.c\"" \
    "$here/agent.c" -o "$here/bin/agent-$1"
