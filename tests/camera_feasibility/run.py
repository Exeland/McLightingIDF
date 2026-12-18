"""LED-MAP-005A — проверка чтения пикселей IP-камеры из браузера.

Запуск из корня репозитория:
    python tests/camera_feasibility/run.py
        Валидация стенда: имитация камеры в двух режимах (без CORS и с CORS)
        с прогоном headless Chrome и сверкой ожидаемых исходов.

    python tests/camera_feasibility/run.py --real http://10.72.78.13:4444
        Прогон против реальной камеры из двух http-origin (127.0.0.1 и LAN-IP).

    python tests/camera_feasibility/run.py --serve
        Только серверы стенда: открыть camera_test.html вручную в браузере.

Требуется websocket-client (pip install websocket-client) и Chrome/Edge.
Результаты: .scratch/led-map-005a/<scenario>.json
"""
import argparse
import io
import json
import pathlib
import shutil
import socket
import subprocess
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit

import websocket

HERE = pathlib.Path(__file__).resolve().parent
SCRATCH = pathlib.Path('.scratch/led-map-005a')
PAGE_PORT, CAM_PORT, CDP_PORT = 8791, 8792, 9341


def make_fixture(path):
    """320x240 JPEG: красный градиент по X, зелёный по Y. Пиксель (1,1) ≠ (0,0),
    чтобы тест ловил не только чтение, но и правильность координат."""
    from PIL import Image
    img = Image.new('RGB', (320, 240))
    px = img.load()
    for y in range(240):
        for x in range(320):
            px[x, y] = (100 + x // 2, 60 + y // 3, 40)
    img.save(path, 'JPEG', quality=80)
    return img.size


class StandCam(BaseHTTPRequestHandler):
    """Имитация камеры. Режим: 'nocors' (как большинство Android-приложений),
    'cors' (Access-Control-Allow-Origin: *), 'auth' (401 Basic)."""
    mode = 'nocors'
    jpeg = None
    served = 0

    def log_message(self, *_):
        pass

    def _headers(self, status, length, ctype, extra=()):
        self.send_response(status)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(length))
        self.send_header('Cache-Control', 'no-store, no-cache')
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()

    def do_GET(self):
        path = urlsplit(self.path).path
        StandCam.served += 1
        if path in ('/video/snapshot', '/shot.jpg'):
            if StandCam.mode == 'auth':
                self.send_response(401)
                self.send_header('WWW-Authenticate', 'Basic realm="cam"')
                self.send_header('Content-Length', '0')
                self.end_headers()
                return
            extra = [('Access-Control-Allow-Origin', '*')] if StandCam.mode == 'cors' else ()
            self._headers(200, len(StandCam.jpeg), 'image/jpeg', extra)
            self.wfile.write(StandCam.jpeg)
        elif path == '/video/mjpeg':
            extra = [('Access-Control-Allow-Origin', '*')] if StandCam.mode == 'cors' else ()
            self.send_response(200)
            self.send_header('Content-Type', 'multipart/x-mixed-replace; boundary=frame')
            self.send_header('Cache-Control', 'no-store, no-cache')
            for k, v in extra:
                self.send_header(k, v)
            self.end_headers()
            try:
                for _ in range(600):                     # ~60 c максимум, затем конец потока
                    self.wfile.write(b'--frame\r\nContent-Type: image/jpeg\r\n'
                                     b'Content-Length: ' + str(len(StandCam.jpeg)).encode() + b'\r\n\r\n')
                    self.wfile.write(StandCam.jpeg)
                    self.wfile.write(b'\r\n')
                    self.wfile.flush()
                    time.sleep(.1)
            except (BrokenPipeError, ConnectionResetError):
                pass
        elif (HERE / path.lstrip('/')).is_file() and '..' not in path:
            data = (HERE / path.lstrip('/')).read_bytes()
            self._headers(200, len(data), 'text/html' if path.endswith('.html') else 'application/octet-stream')
            self.wfile.write(data)
        else:
            self._headers(404, 0, 'text/plain')


class PageServer(SimpleHTTPRequestHandler):
    """Отдаёт camera_test.html как отдельный origin (кросс-доменный к камере)."""

    def __init__(self, *a, **kw):
        super().__init__(*a, directory=str(HERE), **kw)

    def log_message(self, *_):
        pass

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (ConnectionResetError, BrokenPipeError):
            self.close_connection = True


class Chrome:
    def __init__(self, port):
        targets = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/list', timeout=5))
        url = next(t['webSocketDebuggerUrl'] for t in targets if t['type'] == 'page')
        self.ws = websocket.create_connection(url, timeout=30, suppress_origin=True)
        self.id = 0

    def call(self, method, **params):
        self.id += 1
        self.ws.send(json.dumps(dict(id=self.id, method=method, params=params)))
        while True:
            resp = json.loads(self.ws.recv())
            if resp.get('id') == self.id:
                assert 'error' not in resp, resp
                return resp['result']

    def js(self, expression):
        result = self.call('Runtime.evaluate', expression=expression, returnByValue=True, awaitPromise=True)
        assert 'exceptionDetails' not in result, result
        return result['result'].get('value')

    def wait(self, expression, seconds):
        for _ in range(int(seconds * 2)):
            if self.js(expression):
                return
            time.sleep(.5)
        raise AssertionError(f'timeout waiting {expression}')


def find_browser():
    for exe in (shutil.which('chrome'),
                r'C:\Program Files\Google\Chrome\Application\chrome.exe',
                r'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe',
                shutil.which('msedge'),
                r'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe'):
        if exe and pathlib.Path(exe).is_file():
            return exe
    sys.exit('Chrome/Edge не найден')


def start_chrome(profile):
    exe = find_browser()
    profile = pathlib.Path(profile).resolve()
    stderr_log = (SCRATCH / 'chrome-stderr.log').open('wb')
    proc = subprocess.Popen([exe, '--headless=new', '--disable-gpu', '--no-first-run',
                             f'--remote-debugging-port={CDP_PORT}',
                             f'--user-data-dir={profile}', '--window-size=1280,1500',
                             'about:blank'],
                            stdout=subprocess.DEVNULL, stderr=stderr_log)
    for _ in range(40):
        try:
            urllib.request.urlopen(f'http://127.0.0.1:{CDP_PORT}/json/version', timeout=1)
            return proc
        except Exception:
            time.sleep(.5)
    proc.kill()
    stderr_log.close()
    tail = (SCRATCH / 'chrome-stderr.log').read_text(errors='replace')[-500:]
    sys.exit(f'{exe} не открыл CDP-порт\n{tail}')


def summarize(name, results, expect_pixels=None):
    print(f'--- {name}')
    for key, res in results.get('tests', {}).items():
        print(f'{res["status"]:8s} {key}  {json.dumps({k: v for k, v in res.items() if k != "status"}, ensure_ascii=False)[:160]}')
    verdict = results.get('verdict') or {}
    print(f'VERDICT  {verdict.get("code")}  pixels={verdict.get("pixelsReadable")}  — {verdict.get("reason")}')
    if expect_pixels is not None and verdict.get('pixelsReadable') != expect_pixels:
        print(f'UNEXPECTED: ожидался pixelsReadable={expect_pixels}')
        return False
    return True


def scenario(chrome, name, page_url, expect_pixels=None):
    chrome.call('Page.navigate', url=page_url)
    chrome.wait('window.__RESULTS && window.__RESULTS.verdict', 420)
    results = chrome.js('window.__RESULTS')
    out = SCRATCH / f'{name}.json'
    out.write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding='utf-8')
    ok = summarize(name, results, expect_pixels)
    print(f'saved: {out}')
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--real', metavar='BASEURL', help='проверить реальную камеру, напр. http://10.72.78.13:4444')
    ap.add_argument('--serve', action='store_true', help='только запустить серверы стенда для ручного прогона')
    args = ap.parse_args()

    SCRATCH.mkdir(parents=True, exist_ok=True)
    fixture = SCRATCH / 'fixture.jpg'
    if not fixture.is_file():
        size = make_fixture(str(fixture))
        print(f'fixture: {fixture} {size[0]}x{size[1]}')
    StandCam.jpeg = fixture.read_bytes()

    page_srv = ThreadingHTTPServer(('0.0.0.0', PAGE_PORT), PageServer)
    cam_srv = ThreadingHTTPServer(('127.0.0.1', CAM_PORT), StandCam)
    for srv in (page_srv, cam_srv):
        threading.Thread(target=srv.serve_forever, daemon=True).start()
    print(f'page: http://127.0.0.1:{PAGE_PORT}/camera_test.html  cam(standin): http://127.0.0.1:{CAM_PORT}')

    if args.serve:
        print('Ctrl+C — остановка')
        try:
            while True:
                time.sleep(3600)
        except KeyboardInterrupt:
            return

    profile = SCRATCH / 'chrome-profile'
    shutil.rmtree(profile, ignore_errors=True)
    proc = start_chrome(profile)
    ok = True
    try:
        chrome = Chrome(CDP_PORT)
        if not args.real:
            StandCam.mode = 'nocors'
            ok &= scenario(chrome, 'standin-nocors',
                           f'http://127.0.0.1:{PAGE_PORT}/camera_test.html?autorun=1&n=4&t=6'
                           f'&base=http://127.0.0.1:{CAM_PORT}', expect_pixels=False)
            StandCam.mode = 'cors'
            ok &= scenario(chrome, 'standin-cors',
                           f'http://127.0.0.1:{PAGE_PORT}/camera_test.html?autorun=1&n=4&t=6'
                           f'&base=http://127.0.0.1:{CAM_PORT}', expect_pixels=True)
        else:
            base = args.real.rstrip('/')
            origins = [f'http://127.0.0.1:{PAGE_PORT}']
            try:
                s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                s.connect((urlsplit(base).hostname, urlsplit(base).port or 80))
                origins.append(f'http://{s.getsockname()[0]}:{PAGE_PORT}')
                s.close()
            except OSError:
                pass
            for i, origin in enumerate(origins):
                ok &= scenario(chrome, f'real-camera-origin{i}',
                               f'{origin}/camera_test.html?autorun=1&base={base}')
    finally:
        try:
            chrome.ws.close()
        except Exception:
            pass
        proc.terminate()
        page_srv.shutdown()
        cam_srv.shutdown()
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
