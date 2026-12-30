"""Compile original SDK and firmware function bodies. Run from repository root."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile

sdk = Path(os.environ.get("IDF_PATH", ".local/esp8266-sdk-v3.4"))
src = sdk / "components/esp_http_server/src"
wifi = Path("user_components/wifi_manager/wifi_manager.c").read_text(encoding="utf8")
app = Path("user_components/http_app/http_app.c").read_text(encoding="utf8")
cfg = Path("sdkconfig").read_text(encoding="utf8")


def functions(source, names):
    for name in names.split():
        pattern = r"^[\w *]+\b" + name + r"\([^;{]*\)\s*\{.*?^\}"
        yield re.search(pattern, source, re.M | re.S)[0]


def extract():
    for key in ("MAX_RETRY_START_AP", "RETRY_TIMER", "SHUTDOWN_AP_TIMER"):
        name = "CONFIG_WIFI_MANAGER_" + key
        yield "#define " + name + " " + re.search("^" + name + r"=(\d+)", cfg, re.M)[1]
    yield from re.findall(r"^#define WM_\w+_MS .*", wifi, re.M)
    yield from functions((src / "util/ctrl_sock.c").read_text(), "cs_create_ctrl_sock cs_free_ctrl_sock")
    yield from functions((src / "httpd_main.c").read_text(), """
        httpd_process_ctrl_msg httpd_thread httpd_server_init httpd_create httpd_delete httpd_start httpd_stop""")
    yield app[app.index("static enum\n{\n  HTTP_STOPPED"):app.index("/* Function implementations */")]
    yield from functions(app, "http_app_finish_stop http_app_stop_sync http_app_start_checked")
    yield from functions(wifi, """
        wm_ticks wm_elapsed wm_ok wm_copy_ssid wm_copy_password wm_read_sta
        wifi_manager_fetch_wifi_sta_config wm_reconcile_services wm_mark_services
        wm_set_mode wm_clear_requests wm_stop_retry wm_stop_shutdown wm_cancel_scan
        wm_start_ap wm_auto_ap wm_schedule_retry wm_connect wm_link_down wm_link_up
        wm_check_sta_settings wm_process_pending wm_stop_ap wm_disconnect wm_process_deadlines""")


Path(".scratch").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=".scratch") as tmp:
    out = Path(tmp).resolve()
    (out / "production.inc").write_text("\n".join(extract()), encoding="utf8")
    exe = out / "net.exe"
    subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Werror",
                    *shlex.split(os.environ.get("FW_NET_CFLAGS", "")),
                    "-I", str(out), str(Path(__file__).with_name("test.c")), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], timeout=10, check=True)
