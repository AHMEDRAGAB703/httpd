#!/bin/bash
# Compare "one thread per connection" (-t 0) with thread pools of different sizes.
# Needs: sudo apt install -y apache2-utils     (provides the "ab" tool)
# Usage: ./bench.sh            (run from the project folder, after make)
N=${N:-20000}          # total requests
C=${C:-100}            # concurrent clients
PORT=${PORT:-8099}
URL=http://127.0.0.1:$PORT/index.html

command -v ab >/dev/null || { echo "ab not found: sudo apt install -y apache2-utils"; exit 1; }
[ -x build/chttpd ] || make || exit 1

printf "%-22s %12s %12s %10s %10s\n" "mode" "req/s" "ms/request" "threads" "RSS(MB)"
for T in 0 2 4 8 16 64; do
    ./build/chttpd -q -p $PORT -r www -t $T 2>/dev/null &
    PID=$!
    sleep 0.5
    OUT=$(ab -q -n $N -c $C $URL 2>&1)
    RPS=$(echo "$OUT" | awk '/Requests per second/ {print $4}')
    MS=$(echo "$OUT" | awk '/Time per request.*\(mean\)/ && !/across/ {print $4}')
    FAILED=$(echo "$OUT" | awk '/Failed requests/ {print $3}')
    THR=$(grep Threads /proc/$PID/status | awk '{print $2}')
    RSS=$(grep VmRSS /proc/$PID/status | awk '{printf "%.1f", $2/1024}')
    if [ $T -eq 0 ]; then NAME="thread per conn"; else NAME="pool of $T"; fi
    printf "%-22s %12s %12s %10s %10s   failed=%s\n" "$NAME" "$RPS" "$MS" "$THR" "$RSS" "$FAILED"
    kill $PID; wait $PID 2>/dev/null
    sleep 1
done