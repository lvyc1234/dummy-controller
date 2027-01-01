"""Adapt the project-local IDF 6.1.1 dispatcher. No SDK files are modified.
Both ports use the exact same session pool, SSL open callback and task.
global_user_ctx is reserved by these two servers for a stable int descriptor.
"""
import sys
from pathlib import Path

src, out = map(Path, sys.argv[1:])
code = src.read_text(encoding="utf8")
def change(before, after):
    global code
    if code.count(before) != 1:
        raise SystemExit("Unsupported esp_http_server implementation: " + before)
    code = code.replace(before, after)

change("httpd_accept_conn(struct httpd_data *hd)", "httpd_accept_conn(struct httpd_data *hd, int listener)")
change("accept(hd->listen_fd,", "accept(listener,")
change("    FD_ZERO(&read_set);", """    FD_ZERO(&read_set);
    int extra = hd->config.global_user_ctx ? *(const int *)hd->config.global_user_ctx : -1;""")
change("    FD_SET(hd->listen_fd, &read_set);", """    FD_SET(hd->listen_fd, &read_set);
        if (extra >= 0) FD_SET(extra, &read_set);""")
change("int maxfd = MAX(hd->listen_fd, tmp_max_fd);",
       "int maxfd = MAX(MAX(hd->listen_fd, extra), tmp_max_fd);")
change("httpd_server(struct httpd_data *hd)", "httpd_server(struct httpd_data *hd, bool *prefer_extra)")
change("    int ret;\n    struct httpd_data *hd = (struct httpd_data *) arg;",
       "    int ret;\n    bool prefer_extra = false;\n    struct httpd_data *hd = (struct httpd_data *) arg;")
change("ret = httpd_server(hd);", "ret = httpd_server(hd, &prefer_extra);")
change("if (FD_ISSET(hd->listen_fd, &read_set)) {", """// Accept at most one per iteration so capacity is rechecked after LRU eviction.
    bool primary = FD_ISSET(hd->listen_fd, &read_set);
    bool secondary = extra >= 0 && FD_ISSET(extra, &read_set);
    if (primary || secondary) {
        int listener = secondary && (!primary || *prefer_extra) ? extra : hd->listen_fd;
        *prefer_extra = listener == hd->listen_fd;""")
change("httpd_accept_conn(hd)", "httpd_accept_conn(hd, listener)")
if not out.exists() or out.read_text(encoding="utf8") != code:
    out.write_text(code, encoding="utf8")
