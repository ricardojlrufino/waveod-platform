#!/bin/sh
# From the PC: stability, performance and xruns of the wavebox that is running on the box, while it plays. See soak.py.
#   soak.sh root@IP [SECONDS]         watches only (60)
#   soak.sh root@IP [SECONDS] load    also with the CPU, the memory and the disk busy (at least 125 s)
# The output is kept in .local/soak. Exit: 0 = passed, 1 = failed, 2 = could not measure.
box=${1:?usage: soak.sh root@IP [SECONDS] [load]}
here=$(cd "$(dirname "$0")" && pwd)
out=$here/../../.local/soak
mkdir -p "$out"
file=$out/$(date +%Y%m%d-%H%M%S).txt
{ ssh -o LogLevel=ERROR -o ServerAliveInterval=15 "$box" python3 -I - "${2:-60}" "$3" < "$here/soak.py"; echo "$?" > "$file.exit"; } | tee "$file"
code=$(cat "$file.exit"); rm -f "$file.exit"
echo "kept in $(readlink -f "$file")"
exit "$code"
