# chttpd

HTTP/1.1 static file server in C (POSIX threads, no dependencies) with a built-in
live dashboard.

    make            build to build/chttpd
    make test       unit + integration tests (thread-per-connection and pool modes)
    make asan       tests under AddressSanitizer/UBSan
    make run        serve ./www on port 8080
    make run PORT=9000 ROOT=/some/dir

    ./build/chttpd -p 9000 -r www          one thread per connection (default)
    ./build/chttpd -t 4                    thread pool with 4 workers

Open http://localhost:8080 for the site and http://localhost:8080/dashboard.html
for the live dashboard (stats, recent requests, request tester).

Features: GET/HEAD/OPTIONS, persistent connections, pipelining,
If-Modified-Since (304), MIME types, path traversal and symlink-escape
protection, 400/403/404/405/413/414/501/505 handling, timeouts,
connection limit, JSON stats at /api/stats, graceful shutdown on SIGINT/SIGTERM.

## Origin and team contributions

The project started from provided starting code. Our additions, each in its own commit:

1. **Error page bytes counted.** Error responses (404, 400, ...) were sent but not
   counted in the access log and `/api/stats`. `http_send_error` now returns the bytes
   sent, `send_error_status` records them, and `test_error_bytes_counted` checks it.
2. **Thread pool (`-t N`).** Optional pool of N worker threads fed by a bounded queue
   (mutex + condition variable). When the queue is full the server answers 503.
   Shutdown drains the queue and joins the workers. The whole test suite runs in
   both modes (`test_server pool`).
3. **Benchmark script (`bench.sh`).** Compares thread-per-connection with pools of
   2 to 64 workers using ApacheBench (`sudo apt install apache2-utils`).

## Known limitations

- A client sending one byte at a time can hold a connection (the 5 s timeout is per read).
- `/dir` without a trailing slash is not redirected.
- `-p` is not validated for non-numeric input.
- 408 and 503 responses are not recorded in the stats.
- No HTTPS, chunked encoding, Range requests or IPv6.
- With a small pool, idle keep-alive connections hold workers for up to 5 s.
- `bench.sh` is a single run per mode; its thread and memory figures for
  thread-per-connection are read after the load ends, so they are not peak values.
