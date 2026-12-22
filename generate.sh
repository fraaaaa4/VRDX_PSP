#!/bin/sh
# generate.sh "Virtua Racing Deluxe (USA).32x" : translates the program in your own ROM to C, into gen/. Once is enough.
set -e
[ -f "$1" ] || { echo "usage: sh generate.sh \"Virtua Racing Deluxe (USA).32x\""; exit 1; }
rom=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
cd "$(dirname "$0")"
sum=$( (sha1sum "$rom" 2>/dev/null || shasum "$rom") | cut -d' ' -f1)
[ "$sum" = 18dfdeb50780c2623e60a6587d7ed701a1cf81f1 ] || { echo "Not the ROM this port is made for: Virtua Racing Deluxe (USA), SHA-1 18dfdeb50780c2623e60a6587d7ed701a1cf81f1"; exit 1; }
mkdir -p gen
python3 tools/gen68.py "$rom" gen tools/trace.txt > /dev/null
python3 tools/gensh2.py "$rom" gen tools/trace.txt > /dev/null
echo "gen/ is ready: now run make"
