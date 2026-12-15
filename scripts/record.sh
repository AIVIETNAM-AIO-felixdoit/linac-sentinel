#!/bin/bash
# Record the bridge stream from a real QNX run into a replay file for the
# hosted demo. Usage: scripts/record.sh <seconds> <out.jsonl> [url]
SECS=${1:?usage: record.sh <seconds> <out.jsonl> [url]}
OUT=${2:?usage: record.sh <seconds> <out.jsonl> [url]}
URL=${3:-http://localhost:8080/events}
curl -sN -m "$SECS" "$URL" | sed -n 's/^data: //p' > "$OUT"
echo "recorded $(wc -l < "$OUT") frames to $OUT"
