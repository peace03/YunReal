#!/bin/bash
# record.sh <page folder of bundle.mjs> <new capture folder> <python with websockets>
# Serves the page on 127.0.0.1, runs plan.json in a hidden headless browser and reads the GPU resources back. All paths absolute.
here="$(cd "$(dirname "$0")" && pwd)"; page="$1"; out="$2"; py="$3"
rm -rf "$out"; mkdir -p "$out"; cd "$out" || exit 1
python -I -m http.server 8123 --bind 127.0.0.1 --directory "$page" > server.log 2>&1 </dev/null & server=$!
( for i in $(seq 400); do [ -e ready ] && break; sleep 0.5; done
  "$py" "$(cygpath -m "$here/readable.py")" "$out" "$out/rd.json" </dev/null && echo "[[\"read\",\"$out/rd.json\"]]" > next.tmp && mv next.tmp next.json ) &
timeout 280 "$py" -u "$(cygpath -m "$here/cap.py")" "$out" "$(cygpath -m "$here/plan.json")" </dev/null; code=$?
kill $server; exit $code
