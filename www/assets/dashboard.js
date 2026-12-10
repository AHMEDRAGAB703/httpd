(function () {
    "use strict";

    var $ = function (id) { return document.getElementById(id); };
    var fmt = window.chttpd;
    var MAX_SAMPLES = 60;
    var samples = [];
    for (var z = 0; z < MAX_SAMPLES; z++) {
        samples.push(0);
    }
    var lastTotal = null;
    var lastTime = 0;

    function setOnline(on) {
        $("conn-dot").className = on ? "dot live" : "dot off";
        $("conn-text").textContent = on ? "Live" : "Offline";
    }

    function drawSpark() {
        var w = 300;
        var h = 100;
        var max = Math.max(1, Math.max.apply(null, samples));
        var pts = samples.map(function (v, i) {
            var x = (i / (MAX_SAMPLES - 1)) * w;
            var y = h - (v / max) * (h - 8) - 4;
            return x.toFixed(1) + "," + y.toFixed(1);
        });
        $("spark-line").setAttribute("points", pts.join(" "));
        $("spark-area").setAttribute("points", "0," + h + " " + pts.join(" ") + " " + w + "," + h);
        $("rps-max").textContent = "peak " + max.toFixed(max < 10 ? 1 : 0) + " req/s";
    }

    function pillClass(status) {
        return "pill s" + Math.floor(status / 100);
    }

    function cell(text, cls) {
        var td = document.createElement("td");
        if (cls) {
            td.className = cls;
        }
        td.textContent = text;
        return td;
    }

    function renderRecent(list) {
        var body = $("recent-body");
        body.textContent = "";
        $("recent-empty").style.display = list.length ? "none" : "block";
        list.forEach(function (e) {
            var tr = document.createElement("tr");
            tr.appendChild(cell(new Date(e.time * 1000).toLocaleTimeString()));
            tr.appendChild(cell(e.peer));

            var tdm = document.createElement("td");
            var b = document.createElement("span");
            b.className = "badge " + e.method;
            b.textContent = e.method;
            tdm.appendChild(b);
            tr.appendChild(tdm);

            tr.appendChild(cell(e.path, "path"));

            var tds = document.createElement("td");
            var p = document.createElement("span");
            p.className = pillClass(e.status);
            p.textContent = e.status;
            tds.appendChild(p);
            tr.appendChild(tds);

            tr.appendChild(cell(fmt.fmtBytes(e.bytes), "num"));
            body.appendChild(tr);
        });
    }

    function render(d) {
        $("s-uptime").textContent = fmt.fmtUptime(d.uptime);
        $("s-active").textContent = d.active;
        $("s-requests").textContent = fmt.fmtNumber(d.total_requests);
        $("s-bytes").textContent = fmt.fmtBytes(d.bytes_sent);
        $("s-conns").textContent = fmt.fmtNumber(d.total_connections);

        var now = Date.now();
        if (lastTotal !== null) {
            var dt = (now - lastTime) / 1000;
            var rate = dt > 0 ? Math.max(0, (d.total_requests - lastTotal) / dt) : 0;
            samples.push(rate);
            if (samples.length > MAX_SAMPLES) {
                samples.shift();
            }
            $("s-rps").textContent = rate.toFixed(rate < 10 ? 1 : 0);
        }
        lastTotal = d.total_requests;
        lastTime = now;
        drawSpark();

        var c = d.classes;
        var total = c["2xx"] + c["3xx"] + c["4xx"] + c["5xx"];
        ["2", "3", "4", "5"].forEach(function (k) {
            var v = c[k + "xx"];
            $("bar-" + k).style.width = (total ? (v / total) * 100 : 0) + "%";
            $("cnt-" + k).textContent = fmt.fmtNumber(v);
        });

        renderRecent(d.recent);
    }

    function poll() {
        fetch("/api/stats", { cache: "no-store" })
            .then(function (r) {
                if (!r.ok) {
                    throw new Error("bad status");
                }
                return r.json();
            })
            .then(function (d) {
                setOnline(true);
                render(d);
            })
            .catch(function () {
                setOnline(false);
            });
    }

    function textOf(res, method) {
        if (method === "HEAD") {
            return Promise.resolve("(HEAD response has no body)");
        }
        var ct = res.headers.get("content-type") || "";
        if (/text|json|xml|javascript/.test(ct)) {
            return res.text().then(function (t) {
                return t.length > 4000 ? t.slice(0, 4000) + "\n... truncated" : t;
            });
        }
        return res.arrayBuffer().then(function (b) {
            return b.byteLength ? "[binary data, " + b.byteLength + " bytes]" : "(empty body)";
        });
    }

    function send() {
        var method = $("t-method").value;
        var path = $("t-path").value.trim() || "/";
        if (path.charAt(0) !== "/") {
            path = "/" + path;
        }
        $("t-path").value = path;

        var opts = { method: method, cache: "no-store" };
        if (method === "POST") {
            opts.body = "test";
        }

        var t0 = performance.now();
        fetch(path, opts)
            .then(function (res) {
                var ms = performance.now() - t0;
                var lines = [];
                res.headers.forEach(function (v, k) {
                    lines.push(k + ": " + v);
                });
                return textOf(res, method).then(function (text) {
                    $("t-status").className = pillClass(res.status);
                    $("t-status").textContent = res.status;
                    $("t-text").textContent = res.statusText + " \u00B7 " + ms.toFixed(1) + " ms";
                    $("t-headers").textContent = lines.join("\n");
                    $("t-body").textContent = text;
                });
            })
            .catch(function (err) {
                $("t-status").className = "pill s5";
                $("t-status").textContent = "ERR";
                $("t-text").textContent = String(err);
                $("t-headers").textContent = "";
                $("t-body").textContent = "";
            });
    }

    document.addEventListener("DOMContentLoaded", function () {
        $("t-send").addEventListener("click", send);
        $("t-path").addEventListener("keydown", function (e) {
            if (e.key === "Enter") {
                send();
            }
        });
        document.querySelectorAll(".chip").forEach(function (chip) {
            chip.addEventListener("click", function () {
                $("t-method").value = chip.getAttribute("data-method") || "GET";
                $("t-path").value = chip.getAttribute("data-path");
                send();
            });
        });
        poll();
        setInterval(poll, 1000);
    });
})();
