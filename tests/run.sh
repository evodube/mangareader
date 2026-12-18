#!/bin/sh
# Builds and runs tests/names_test.cpp with g++ (Linux / WSL / MSYS2). Needs a miniz checkout:
#   git clone --depth 1 --branch 3.0.2 https://github.com/richgel999/miniz.git /tmp/miniz
set -e
MINIZ=${MINIZ:-/tmp/miniz}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(mktemp -d)
printf '#pragma once\n#define MINIZ_EXPORT\n' > "$OUT/miniz_export.h"
python3 "$ROOT/tests/make_data.py" "$OUT/data"
gcc -c -O1 -I"$OUT" -I"$MINIZ" "$MINIZ/miniz.c" "$MINIZ/miniz_zip.c" "$MINIZ/miniz_tinfl.c" "$MINIZ/miniz_tdef.c"
mv ./*.o "$OUT/"
g++ -std=c++20 -O1 -Wall -Wextra -I"$ROOT/src" -I"$OUT" -I"$MINIZ" "$ROOT/tests/names_test.cpp" "$ROOT/src/Names.cpp" "$ROOT/src/Archive.cpp" "$ROOT/src/Library.cpp" "$OUT"/*.o -o "$OUT/names_test"
"$OUT/names_test" "$OUT/data"
