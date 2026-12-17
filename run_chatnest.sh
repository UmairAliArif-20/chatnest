#!/usr/bin/env bash
set -e
THREADS=${1:-8}
make
./engine/chatnest_server 9090 "$THREADS" data &
SERVER_PID=$!
sleep 0.5
echo "ChatNest C++ Engine started (PID $SERVER_PID) with $THREADS OpenMP threads."
echo "Open http://127.0.0.1:8080 in your browser. Press Ctrl+C to stop."
trap "kill $SERVER_PID 2>/dev/null || true" EXIT
python3 client/web_client.py 9090 8080
