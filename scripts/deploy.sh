#!/bin/bash
# Build LINAC Sentinel with the QNX 8.0 toolchain and run it on a QNX target.
# Usage: scripts/deploy.sh <target-ip> [arch]
#   arch: x86_64 (QEMU, default) or aarch64le (Raspberry Pi)
set -e
IP=${1:?usage: deploy.sh <target-ip> [arch]}
ARCH=${2:-x86_64}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=/data/home/root/linac
O="-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"

[ -n "$QNX_TARGET" ] || { echo "source ~/qnx800/qnxsdp-env.sh first"; exit 1; }

make -C "$ROOT/qnx" ARCH="$ARCH"
cp "$ROOT/qnx/target/start.sh" "$ROOT/qnx/build/$ARCH/"
chmod +x "$ROOT/qnx/build/$ARCH/start.sh"

# Stop running copies first, a running binary cannot be overwritten.
ssh $O root@"$IP" "mkdir -p $DEST; for p in bridge linacfs legacyd dosimetry turntable interlockd; do slay -f -Q \$p; done; sleep 1; true"
scp -O $O "$ROOT"/qnx/build/"$ARCH"/* root@"$IP":"$DEST"/
ssh $O root@"$IP" "$DEST/start.sh"
