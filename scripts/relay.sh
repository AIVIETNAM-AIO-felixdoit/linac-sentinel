#!/bin/bash
# Forward localhost:8080 on the host to the bridge on the QNX target, so a
# browser on the host (or on Windows through WSL) can reach it.
# Usage: scripts/relay.sh <target-ip> [port]
IP=${1:?usage: relay.sh <target-ip> [port]}
PORT=${2:-8080}
echo "relay: http://localhost:$PORT -> http://$IP:$PORT"
exec socat TCP-LISTEN:"$PORT",fork,reuseaddr TCP:"$IP":"$PORT"
