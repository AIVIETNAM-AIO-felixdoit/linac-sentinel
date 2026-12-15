#!/bin/sh
# Starts LINAC Sentinel on the QNX 8.0 target. SIMULATION ONLY.
# Usage: ./start.sh [bridge-port]
D=$(dirname "$0")
cd "$D" || exit 1
D=$(pwd)
PORT=${1:-8080}

for p in bridge linacfs legacyd dosimetry turntable interlockd; do slay -f -Q $p 2>/dev/null; done
sleep 1

./interlockd  > /tmp/interlockd.log 2>&1 &
sleep 1
on -p 30 ./turntable   > /tmp/turntable.log  2>&1 &
on -p 30 ./dosimetry   > /tmp/dosimetry.log  2>&1 &
./linacfs     > /tmp/linacfs.log    2>&1 &
./legacyd     > /tmp/legacyd.log    2>&1 &
# The bridge is a convenience for the 3D UI, so it runs below the
# safety processes.
on -p 9 ./bridge "$PORT" "$D" > /tmp/bridge.log 2>&1 &
sleep 1

echo "processes:"
pidin -f an | grep -E "interlockd|turntable|dosimetry|linacfs|legacyd|bridge"
echo
cat /dev/linac
