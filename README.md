# chttpd

HTTP/1.1 static file server in C (POSIX threads, no dependencies) with a built-in
live dashboard.

    make            build to build/chttpd
    make test       unit + integration tests
    make asan       tests under AddressSanitizer/UBSan
    make run        serve ./www on port 8080
    make run PORT=9000 ROOT=/some/dir

Open http://localhost:8080 for the site and http://localhost:8080/dashboard.html
for the live dashboard (stats, recent requests, request tester).

Features: GET/HEAD/OPTIONS, persistent connections, pipelining,
If-Modified-Since (304), MIME types, path traversal and symlink-escape
protection, 400/403/404/405/413/414/501/505 handling, timeouts,
connection limit, JSON stats at /api/stats, graceful shutdown on SIGINT/SIGTERM.
