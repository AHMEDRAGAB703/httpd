(function () {
    "use strict";

    var root = document.documentElement;

    try {
        var saved = localStorage.getItem("theme");
        if (saved === "dark" || saved === "light") {
            root.setAttribute("data-theme", saved);
        }
    } catch (e) {}

    function currentTheme() {
        var t = root.getAttribute("data-theme");
        if (t) {
            return t;
        }
        return window.matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light";
    }

    function fmtBytes(n) {
        if (n < 1024) {
            return n + " B";
        }
        var units = ["KB", "MB", "GB", "TB"];
        var v = n;
        var i = -1;
        do {
            v /= 1024;
            i++;
        } while (v >= 1024 && i < units.length - 1);
        return v.toFixed(v >= 100 ? 0 : 1) + " " + units[i];
    }

    function fmtUptime(s) {
        var d = Math.floor(s / 86400);
        var h = Math.floor((s % 86400) / 3600);
        var m = Math.floor((s % 3600) / 60);
        var sec = s % 60;
        if (d > 0) {
            return d + "d " + h + "h";
        }
        if (h > 0) {
            return h + "h " + m + "m";
        }
        if (m > 0) {
            return m + "m " + sec + "s";
        }
        return sec + "s";
    }

    function fmtNumber(n) {
        return Number(n).toLocaleString();
    }

    window.chttpd = {
        fmtBytes: fmtBytes,
        fmtUptime: fmtUptime,
        fmtNumber: fmtNumber
    };

    document.addEventListener("DOMContentLoaded", function () {
        var btn = document.getElementById("theme-toggle");
        if (btn) {
            var paint = function () {
                btn.textContent = currentTheme() === "dark" ? "\u2600" : "\u263E";
            };
            paint();
            btn.addEventListener("click", function () {
                var next = currentTheme() === "dark" ? "light" : "dark";
                root.setAttribute("data-theme", next);
                try {
                    localStorage.setItem("theme", next);
                } catch (e) {}
                paint();
            });
        }

        var path = location.pathname === "/index.html" ? "/" : location.pathname;
        document.querySelectorAll("[data-nav]").forEach(function (a) {
            if (a.getAttribute("href") === path) {
                a.classList.add("active");
            }
        });

        var live = document.getElementById("live-requests");
        if (live) {
            var poll = function () {
                fetch("/api/stats", { cache: "no-store" })
                    .then(function (r) { return r.json(); })
                    .then(function (d) {
                        document.getElementById("live-requests").textContent = fmtNumber(d.total_requests);
                        document.getElementById("live-uptime").textContent = fmtUptime(d.uptime);
                        document.getElementById("live-data").textContent = fmtBytes(d.bytes_sent);
                        document.getElementById("live-dot").className = "dot live";
                    })
                    .catch(function () {
                        document.getElementById("live-dot").className = "dot off";
                    });
            };
            poll();
            setInterval(poll, 3000);
        }
    });
})();
