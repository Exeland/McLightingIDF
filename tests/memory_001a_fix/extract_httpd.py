"""Build host fixtures from the installed SDK source, keeping function bodies intact."""
import sys
from pathlib import Path

sdk, output = map(Path, sys.argv[1:])
src = sdk / "components/esp_http_server/src"
uri = (src / "httpd_uri.c").read_text()
uri = "".join(line for line in uri.splitlines(keepends=True)
              if not line.startswith("#include "))
main = (src / "httpd_main.c").read_text()
lifecycle = main[main.index("static struct httpd_data *httpd_create("):]
assert lifecycle.count("esp_err_t httpd_stop(") == 1
(output / "sdk_httpd.inc").write_text(uri + "\n" + lifecycle)
