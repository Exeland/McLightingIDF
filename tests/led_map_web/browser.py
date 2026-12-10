"""Run from the repo root with headless Chrome CDP on port 9338 and websocket-client."""
import base64
import json
import math
import mimetypes
import os
import pathlib
import re
import struct
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

import websocket


root = pathlib.Path('web_interface')
artifacts = pathlib.Path(os.environ.get('LED_MAP_ARTIFACTS', '.scratch/led-map-ui-001/screenshots'))
index = pathlib.Path('user_components/http_app/web_assets.h').read_text()
bundle = pathlib.Path('user_components/http_app/web_assets.bin').read_bytes()
assets = {}
for path in root.rglob('*'):
    if path.is_file() and 'compressed' not in path.parts:
        name = path.name.replace('.', '')
        offsets = re.search(rf'WEB_OFFSET_{name} (\d+)', index)
        if offsets:
            length = int(re.search(rf'WEB_LENGTH_{name} (\d+)', index)[1])
            start = int(offsets[1])
            assets[path.relative_to(root).as_posix()] = bundle[start:start + length]


def mode_catalog(locale):
    registry = pathlib.Path('user_components/WS2812FX-idf/ws2812fx_modes.def').read_text(encoding='utf-8')
    names, dimensions = [], []
    for kind, mode_id, en, ru in re.findall(
            r'^WS2812FX_(FIRST_MODE|MODE|SPATIAL_MODE)\((\d+), \w+, \w+, ("[^"]*"), ("[^"]*")\)$',
            registry, re.MULTILINE):
        assert int(mode_id) == len(names)
        names.append(json.loads(en if locale == 'en' else ru))
        dimensions.append(2 if kind == 'SPATIAL_MODE' else 1)
    return dict(names=names, dimensions=dimensions)


def sample_map():
    data = bytearray(struct.pack('<4H', 1, 128, 32, 24) + bytes(272))
    for i in range(64):
        angle = math.tau * i / 64
        x = round(15.5 + 0.72 * 16 * math.sin(angle)**3)
        y = round(11 - 0.57 * (13 * math.cos(angle) - 5 * math.cos(2 * angle) - 2 * math.cos(3 * angle) - math.cos(4 * angle)))
        data[8 + 2*i:10 + 2*i] = bytes((x, y))
        data[264 + i//8] |= 1 << (i % 8)
    return bytes(data)


class Stand(BaseHTTPRequestHandler):
    calls = []
    locale, count = 'ru', 128
    stored = sample_map()
    mode, selected, command = 'normal', -1, 0
    light, effect = 'OFF', 0
    fault = None
    schema = None

    def log_message(self, *_):
        pass

    def send(self, value=None, status=200, mime=None, gzip=False):
        binary = isinstance(value, bytes)
        data = value if binary else json.dumps(value).encode()
        self.send_response(status)
        self.send_header('Content-Type', mime or ('application/octet-stream' if binary else 'application/json'))
        self.send_header('Cache-Control', 'no-store')
        if gzip:
            self.send_header('Content-Encoding', 'gzip')
        self.end_headers()
        self.wfile.write(data)

    def request(self):
        cls = type(self)
        url = urlsplit(self.path)
        route = url.path.lstrip('/')
        body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        cls.calls.append((self.command, route, url.query, body))
        if cls.fault == 'auth' and (route in ('ledmap.json', 'ledmap.bin') or route.startswith('ledidentify')):
            self.send({},403)
        elif route == 'ledidentify.json':
            self.send(dict(device_count=cls.count,state=cls.mode,index=cls.selected,last_id=cls.command,
                           timeout_ms=30000,pending=False,last_result='ok',output_valid=True))
        elif route.startswith('ledidentify/'):
            command = route.split('/')[1]
            cls.command += 1
            cls.mode = 'selected' if command == 'select' else 'normal' if command == 'stop' else 'blackout'
            cls.selected = int(parse_qs(url.query)['index'][0]) if command == 'select' else -1
            self.send(dict(command_id=cls.command,result='ok'),504 if cls.fault == 'late' and command == 'select' else 200)
        elif route == 'ledmap.json':
            self.send(dict(stored='present' if cls.stored else 'absent',loaded=bool(cls.stored)),500 if cls.fault == 'read' else 200)
        elif route == 'ledmap.bin':
            if self.command == 'POST':
                assert self.headers.get('Content-Type') == 'application/octet-stream'
                cls.stored = body
                if cls.fault == 'write':
                    self.close_connection = True
                else:
                    self.send({'ok':True})
            elif self.command == 'DELETE':
                cls.stored = None
                self.send({'ok':True})
            elif cls.stored:
                self.send(cls.stored)
            else:
                self.send({},404)
        elif route == 'sett_mqtt.json':
            query = parse_qs(url.query)
            value = json.loads((root / route).read_bytes())
            value.update(profile='custom',username='rocket' if query.get('profile') == ['rocket'] else 'user',
                         host='broker.local',base_topic='test',client_id='',password_set=True,enabled=False)
            self.send(value)
        elif route == 'modes.json':
            self.send(mode_catalog(cls.locale))
        elif route == 'state.json':
            self.send(dict(state=cls.light,mode=cls.effect,color=[25,30,40],speed=100,brghtns=30))
        elif route == 'run':
            command = parse_qs(url.query)['cmd'][0]
            if command.startswith('setpower '):
                cls.light = command.split()[1]
            if command.startswith('setmode '):
                cls.effect = int(command.split()[1])
            self.send(b'OK', mime='text/plain')
        elif route.startswith('sett_') and self.command == 'POST':
            self.send(b'OK', mime='text/plain')
        elif route == 'sett_menu.json' and cls.schema is not None:
            self.send(cls.schema)
        elif (route := 'lang/' + cls.locale + '.lang' if route == 'lang/default.lang' else route) in assets:
            mime = 'application/json' if route.endswith('.lang') else mimetypes.guess_type(route)[0]
            self.send(assets[route],mime=mime,gzip=True)
        elif route and '..' not in pathlib.PurePosixPath(route).parts and (root / route).is_file():
            self.send((root / route).read_bytes(),mime=mimetypes.guess_type(route)[0])
        else:
            self.send({},404)

    do_GET = do_POST = do_DELETE = request


class Chrome:
    def __init__(self):
        port = int(os.environ.get('LED_MAP_CDP_PORT', '9338'))
        targets = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/list'))
        url = next(target['webSocketDebuggerUrl'] for target in targets if target['type'] == 'page')
        self.ws = websocket.create_connection(url, timeout=20, suppress_origin=True)
        self.id = 0

    def call(self, method, **params):
        self.id += 1
        self.ws.send(json.dumps(dict(id=self.id,method=method,params=params)))
        while True:
            response = json.loads(self.ws.recv())
            if response.get('id') == self.id:
                assert 'error' not in response, response
                return response['result']

    def js(self, expression):
        result = self.call('Runtime.evaluate',expression=expression,returnByValue=True,awaitPromise=True)
        assert 'exceptionDetails' not in result, result
        return result['result'].get('value')

    def wait(self, expression):
        for _ in range(60):
            if self.js(expression):
                return
            time.sleep(.1)
        raise AssertionError(expression)

    def click(self, action):
        self.js(f'document.querySelector(`[data-action="{action}"]`).click()')

    def tool(self, name):
        self.js(f"document.querySelector(`[data-tool=\"{name}\"]`).click()")

    def screenshot(self, name):
        bounds = self.call('Page.getLayoutMetrics')['cssContentSize']
        clip = dict(x=0,y=0,width=bounds['width'],height=bounds['height'],scale=1)
        data = self.call('Page.captureScreenshot', format='png',captureBeyondViewport=True,clip=clip)['data']
        (artifacts / name).write_bytes(base64.b64decode(data))

    def start(self, width):
        self.call('Emulation.setDeviceMetricsOverride',width=width,height=1000,deviceScaleFactor=1,mobile=width < 500)
        self.call('Page.navigate',url='http://127.0.0.1:8769/settings.html')
        self.wait("!!document.querySelector('[data-group=map_editor]')")
        self.js("window.confirm = () => true")

    def editor(self):
        self.js("document.querySelector('[data-group=map_editor]').click()")
        self.wait("location.pathname === '/ledmap.html' && document.querySelector('#ledMapView fieldset')?.disabled === false")
        self.js("window.confirm = () => true")

    def cell(self, x, y):
        return self.js(f"""(() => {{
            const r = document.querySelector('canvas').getBoundingClientRect();
            const w = +document.querySelector('[name=width]').value;
            const h = +document.querySelector('[name=height]').value;
            const s = Math.min((r.width-12)/w,(r.height-12)/h);
            return {{x:r.left + (r.width-w*s)/2 + ({x}+.5)*s,y:r.top + (r.height-h*s)/2 + ({y}+.5)*s}};
        }})()""")

    def tap(self, x, y):
        target = self.cell(x,y)
        self.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[target])
        self.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])

    def mouse(self, kind, x, y, button='left'):
        self.call('Input.dispatchMouseEvent',type=kind,button=button,clickCount=1,x=x,y=y)

    def assigned(self):
        return self.js("document.querySelector('[data-role=assigned]').textContent")

    def next_number(self):
        return self.js("document.querySelector('[name=next]').value")


def check_resize(chrome):
    stored = Stand.stored
    chrome.start(1280)
    chrome.editor()
    chrome.js("""(() => {
        const clipboard = Object.getOwnPropertyDescriptor(navigator,'clipboard');
        const createURL = URL.createObjectURL, click = HTMLAnchorElement.prototype.click;
        Object.defineProperty(navigator,'clipboard',{value:undefined,configurable:true});
        URL.createObjectURL = blob => { window.resizeExport = blob; return 'blob:resize-test'; };
        HTMLAnchorElement.prototype.click = function () {};
        const ctx = document.querySelector('canvas').getContext('2d');
        const lineTo = ctx.lineTo;
        window.gridEnds = [];
        ctx.lineTo = function (x,y) {
            if (this.strokeStyle === '#34586a') gridEnds.push([x,y]);
            return lineTo.call(this,x,y);
        };
        window.restoreResizeTest = () => {
            if (clipboard) Object.defineProperty(navigator,'clipboard',clipboard);
            else delete navigator.clipboard;
            URL.createObjectURL = createURL;
            HTMLAnchorElement.prototype.click = click;
            ctx.lineTo = lineTo;
        };
    })()""")

    def load(width, height, assignments):
        blob = bytearray(struct.pack('<4H',1,Stand.count,width,height) + bytes(2*Stand.count + (Stand.count+7)//8))
        for index,(x,y) in assignments.items():
            blob[8+2*index:10+2*index] = bytes((x,y))
            blob[8+2*Stand.count+index//8] |= 1 << (index%8)
        Stand.stored = bytes(blob)
        chrome.click('read')
        chrome.wait("!document.querySelector('#ledMapView fieldset').disabled")

    def change(field, value):
        chrome.js(f"""(() => {{
            const input = document.querySelector('[name={field}]');
            input.value = {json.dumps(value)};
            input.dispatchEvent(new Event('change',{{bubbles:true}}));
        }})()""")

    def expect(width, height, assignments, dirty):
        chrome.js("gridEnds.length = 0")
        chrome.click('fit')
        chrome.click('copy')
        text = chrome.js("document.querySelector('[name=json]').value")
        expected = [list(assignments[i]) if i in assignments else None for i in range(Stand.count)]
        draft = json.loads(text)
        assert (draft['width'],draft['height']) == (width,height), draft
        assert draft['points'] == expected
        assert chrome.js("['width','height'].map(name => +document.querySelector('[name='+name+']').value)") == [width,height]
        assert chrome.js("!document.querySelector('[data-role=draft]').hidden") == dirty
        chrome.click('export')
        binary = chrome.js("resizeExport.arrayBuffer().then(buffer => Array.from(new Uint8Array(buffer)))")
        assert struct.unpack_from('<4H',bytes(binary)) == (1,Stand.count,width,height)
        assert chrome.js(f"LedMap.decode(Uint8Array.from({binary})).points") == expected
        canvas = chrome.js("""(() => {
            const {width,height} = document.querySelector('canvas').getBoundingClientRect();
            return [width,height,Math.max(...gridEnds.map(p=>p[0])) - Math.min(...gridEnds.map(p=>p[0])),
                Math.max(...gridEnds.map(p=>p[1])) - Math.min(...gridEnds.map(p=>p[1]))];
        })()""")
        cell = min((canvas[0]-12)/width,(canvas[1]-12)/height)
        assert abs(canvas[2]-width*cell) < 0.1 and abs(canvas[3]-height*cell) < 0.1, canvas

    inner = {2:(0,0),17:(3,2)}
    edge = {2:(0,0),17:(8,3)}
    cases = [
        ('R-01',9,4,inner,'height','5',9,5),
        ('R-02',9,4,inner,'width','10',10,4),
        ('R-03',9,4,inner,'height','3',9,3),
        ('R-04',9,4,inner,'width','8',8,4),
        ('R-05',9,4,edge,'height','3',9,4),
        ('R-06',9,4,edge,'width','8',9,4),
        ('R-07',1,1,{17:(0,0)},'height','256',1,256),
        ('R-08',1,1,{17:(0,0)},'width','256',256,1),
    ]
    try:
        for case,w,h,assignments,field,value,new_w,new_h in cases:
            load(w,h,assignments)
            change(field,value)
            try:
                expect(new_w,new_h,assignments,(w,h)!=(new_w,new_h))
            except AssertionError as error:
                raise AssertionError(f'{case}: expected {new_w}x{new_h}: {error}') from error
            print(f'PASS {case} {new_w}x{new_h}')
        load(9,4,inner)
        change('height','5')
        expect(9,5,inner,True)
        chrome.click('undo')
        expect(9,4,inner,False)
        chrome.click('redo')
        expect(9,5,inner,True)
        print('PASS R-09 resize undo/redo')
        load(9,4,inner)
        for field in ('width','height'):
            for value in ('','0','-1','257','3.5'):
                change(field,value)
                expect(9,4,inner,False)
        print('PASS invalid and empty dimension fields')
    finally:
        chrome.js("restoreResizeTest()")
        Stand.stored = stored
        chrome.click('read')
        chrome.wait("!document.querySelector('#ledMapView fieldset').disabled")


def main():
    artifacts.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer(('127.0.0.1',8769),Stand)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    chrome = Chrome()
    try:
        check_resize(chrome)
        if os.environ.get('LED_MAP_RESIZE_ONLY'):
            return
        layouts = [(locale,width) for locale in ('ru','en') for width in (320,360,390,600)]
        for locale,width in layouts + [('en',1280)]:
            print(f'Checking {locale} at {width}px', flush=True)
            Stand.locale = locale
            Stand.calls.clear()
            chrome.start(width)
            assert chrome.js("document.querySelector('#menuList nav a[href=\"settings.html\"]') !== null")
            assert not any(route.startswith(('ledmap.', 'ledidentify')) for _,route,_,_ in Stand.calls[-7:])
            assert chrome.js("""(() => {
                const link = document.querySelector('[data-group=map_editor] strong');
                const heading = document.querySelector('#settingsList summary');
                return Math.abs(link.getBoundingClientRect().left -
                    heading.getBoundingClientRect().left - parseFloat(getComputedStyle(heading).paddingLeft)) < 1;
            })()""")
            if width == 390:
                chrome.screenshot(f'settings-{locale}-390.png')
            chrome.editor()
            assert chrome.js("document.querySelector('#menuList').hidden && document.querySelector('#ledMapView').hidden === false")
            assert chrome.js("document.documentElement.scrollWidth <= innerWidth")
            assert chrome.js("document.querySelector('#ledMapView').scrollWidth <= document.querySelector('#ledMapView').clientWidth")
            assert chrome.js("""[...document.querySelectorAll('.map-tools button span')].every(label => {
                const text = document.createRange();
                text.selectNodeContents(label);
                return text.getClientRects().length === 1 &&
                    text.getBoundingClientRect().width <= label.closest('button').clientWidth;
            })""")
            assert chrome.js("""(() => {
                const count = document.querySelector('[data-role=assigned]');
                const text = document.createRange();
                text.selectNodeContents(count);
                return text.getClientRects().length === 1;
            })()""")
            if width <= 360:
                assert chrome.js("""(() => {
                    const button = action => document.querySelector('[data-action=' + action + ']').getBoundingClientRect();
                    return button('identify').top === button('zoom-out').top && button('fit').top > button('identify').top;
                })()""")
            chrome.screenshot(f'editor-{locale}-{width}.png')
            if width == 390 and locale == 'ru':
                assert chrome.js("document.querySelector('[data-tool=select]').getAttribute('aria-pressed') === 'true'")
                chrome.tap(15,10)
                assert chrome.assigned().endswith('64 / 128')
                chrome.screenshot('cell-empty-ru-390.png')
                chrome.click('cell-add')
                chrome.click('cell-add')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 2")
                chrome.click('cell-remove')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 1")
                chrome.click('undo')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 2")
                for _ in range(7):
                    chrome.click('zoom-in')
                chrome.screenshot('cell-multiple-ru-390.png')
                chrome.click('fit')
                chrome.click('cell-find')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'selected'")
                chrome.screenshot('identify-ru-390.png')
                chrome.click('blackout')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'blackout'")
                chrome.click('identify')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'normal'")
                chrome.click('zoom-in')
                chrome.click('zoom-in')
                chrome.click('hand')
                center = chrome.js("(() => {const r=document.querySelector('canvas').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()")
                moved = dict(x=center['x'] + 30,y=center['y'])
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[center])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',touchPoints=[moved])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                assert chrome.assigned().endswith('66 / 128')
                assert chrome.js("!document.querySelector('[data-role=cell]').hidden")
                chrome.click('hand')
                chrome.click('fit')
                assert chrome.js("document.querySelector('[data-role=zoom]').textContent === '100%'")
                chrome.tool('pencil')
                chrome.click('new')
                assert chrome.assigned().endswith('0 / 128')
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[name=next]').value === '2'")
                assert '1 / 128' in chrome.assigned()
                chrome.tool('eraser')                 # finger erases with the active tool
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('0 / 128')")
                assert chrome.next_number() == '2'    # erase never moves the cursor
                chrome.click('undo')                  # one stroke is one undo entry
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('1 / 128')")
                chrome.click('redo')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('0 / 128')")
                chrome.tool('pencil')
                assert chrome.next_number() == '1'
                # A second stroke on the same cell assigns another LED.
                chrome.tap(0,0)                       # assign the next free number
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('1 / 128')")
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                # Two-finger pinch must not draw: a stroke begun by the first finger is cancelled.
                chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[chrome.cell(3,3)])
                chrome.call('Input.dispatchTouchEvent',type='touchStart',
                            touchPoints=[chrome.cell(3,3),chrome.cell(9,6)])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',
                            touchPoints=[dict(x=chrome.cell(3,3)['x']-10,y=chrome.cell(3,3)['y']-6),
                                         dict(x=chrome.cell(9,6)['x']+10,y=chrome.cell(9,6)['y']+6)])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert '2 / 128' in chrome.assigned()  # the pinch drew and erased nothing
                assert chrome.next_number() == '3'     # the cancelled stroke spent nothing
                # Two-finger zoom changes the canvas picture.
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                chrome.call('Input.dispatchTouchEvent',type='touchStart',
                            touchPoints=[chrome.cell(2,2),chrome.cell(10,6)])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',
                            touchPoints=[dict(x=chrome.cell(2,2)['x']-20,y=chrome.cell(2,2)['y']-10),
                                         dict(x=chrome.cell(10,6)['x']+20,y=chrome.cell(10,6)['y']+10)])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                chrome.click('back')
                chrome.wait("document.querySelector('#ledMapView dialog').open")
                chrome.click('leave-cancel')
                assert chrome.js("!document.querySelector('#ledMapView').hidden")
                chrome.click('read')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('64 / 128')")
            if width == 1280:
                # Mouse: drag with either tool, wheel zooms, middle button pans.
                chrome.tool('pencil')
                chrome.click('new')
                target = chrome.cell(0,0)
                chrome.mouse('mousePressed',**target)
                point = chrome.cell(2,0)
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='left',buttons=1,x=point['x'],y=point['y'])
                chrome.mouse('mouseReleased',**chrome.cell(3,0))
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('4 / 128')")
                assert chrome.next_number() == '5'
                chrome.js("const next = document.querySelector('[name=next]'); next.value = '12'; next.dispatchEvent(new Event('change', {bubbles:true}))")
                assert chrome.next_number() == '12'
                chrome.tool('pencil')
                assert chrome.next_number() == '5'
                chrome.mouse('mousePressed',**chrome.cell(3,0))
                chrome.mouse('mouseReleased',**chrome.cell(3,0))
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('5 / 128')")
                chrome.tool('eraser')
                target = chrome.cell(3,0)
                chrome.mouse('mousePressed',**target)
                point = chrome.cell(1,1)
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='left',buttons=1,x=point['x'],y=point['y'])
                chrome.mouse('mouseReleased',**point)
                # The composite cell erases both its LEDs; the path frees (2,0); (0,0) and (1,0) survive.
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                point = chrome.js("(() => {const r=document.querySelector('canvas').getBoundingClientRect();return {x:r.left+r.width/2,y:r.top+r.height/2};})()")
                chrome.call('Input.dispatchMouseEvent',type='mouseWheel',x=point['x'],y=point['y'],deltaX=0,deltaY=-120)
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                chrome.call('Input.dispatchMouseEvent',type='mousePressed',button='middle',clickCount=1,x=point['x'],y=point['y'])
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='middle',buttons=4,x=point['x']+40,y=point['y']+20)
                chrome.call('Input.dispatchMouseEvent',type='mouseReleased',button='middle',x=point['x']+40,y=point['y']+20)
                # Range exhaustion: set the next number to the last one and use it.
                chrome.tool('pencil')
                chrome.js("const n=document.querySelector('[name=next]'); n.value='128'; n.dispatchEvent(new Event('change',{bubbles:true}));")
                assert chrome.next_number() == '128'
                chrome.tap(15,7)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('3 / 128')")
                assert chrome.next_number() == ''      # exhausted, no wraparound
                chrome.tap(14,7)                       # further attempts stop numbering
                assert '3 / 128' in chrome.assigned()
                chrome.click('undo')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                assert chrome.next_number() == '128'
            if width == 390:
                chrome.js("document.querySelector('#ledMapView details').open=true")
            chrome.click('back')
            chrome.wait("location.pathname === '/settings.html' || document.querySelector('#ledMapView dialog')?.open")
            chrome.js("if (document.querySelector('#ledMapView dialog')?.open) document.querySelector('[data-action=leave-discard]').click()")
            chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        print('PASS Chromium RU/EN widths 320/360/390/600 and desktop, sequential pencil, eraser, undo/redo,'
              ' composite, pinch cancel, pinch zoom, mouse drag/erase/wheel/pan, exhaustion')

        chrome.editor()
        chrome.tool('pencil')
        chrome.click('identify')
        chrome.wait("document.querySelector('[data-role=identify]').textContent.includes('· 1')")
        Stand.fault = 'late'
        target = chrome.cell(0,0)               # far corner of the heart fixture: empty
        chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[target])
        chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
        chrome.wait("document.querySelector('[data-role=identify]').textContent.includes('· 65')")
        chrome.click('blackout')
        chrome.wait("document.querySelector('[data-role=identify]').textContent === lang('map_identify_blackout')")
        Stand.fault = None
        chrome.click('new')
        chrome.js("""(() => {
            const input = document.querySelector('[name=import]');
            const carrier = new DataTransfer();
            carrier.items.add(new File([LedMap.encode(LedMap.generate(128,16,8,'rect','row'))], 'map.bin'));
            input.files = carrier.files; input.dispatchEvent(new Event('change',{bubbles:true}));
        })()""")
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_import_ready')")
        chrome.click('preview')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_preview')")
        chrome.click('generate')
        chrome.js("Object.defineProperty(navigator,'clipboard',{value:undefined,configurable:true})")
        chrome.click('copy')
        assert chrome.js("JSON.parse(document.querySelector('[name=json]').value).points.length") == 128
        chrome.call('Page.setDownloadBehavior',behavior='allow',downloadPath=str(artifacts.resolve()))
        chrome.click('export')
        for _ in range(40):
            if (artifacts / 'ledmap.bin').exists():
                break
            time.sleep(.1)
        assert (artifacts / 'ledmap.bin').stat().st_size == 280
        assert not any(method in ('POST','DELETE') and route == 'ledmap.bin' for method,route,_,_ in Stand.calls)
        Stand.fault = 'write'
        chrome.click('save')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_write_matches')")
        assert not chrome.js("document.querySelector('#ledMapView').hidden")
        Stand.fault = None
        chrome.click('save')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_saved')")
        chrome.click('delete')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_deleted')")
        assert Stand.stored is None and Stand.mode == 'normal'
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = 'auth'
        chrome.js("document.querySelector('[data-group=map_editor]').click()")
        chrome.wait("document.querySelector('[data-role=notice]') && document.querySelector('[data-role=notice]').textContent === lang('map_session')")
        assert chrome.js("document.querySelector('#ledMapView fieldset').disabled")
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = 'read'
        chrome.js("document.querySelector('[data-group=map_editor]').click()")
        chrome.wait("document.querySelector('[data-role=notice]') && document.querySelector('[data-role=notice]').textContent === lang('map_read_error')")
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = None
        Stand.stored = struct.pack('<4H',1,1,1,1) + bytes([0,0,1])
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/ledmap.html')
        chrome.wait("document.querySelector('#ledMapView fieldset')?.disabled === false")
        assert chrome.js("document.querySelector('[data-role=notice]')?.textContent === lang('map_incompatible')")
        assert len(Stand.stored) == 11
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        print('PASS Chromium IDENTIFY with renumbered selection, simulated late acknowledgement,'
              ' draft-only edits, lost POST reply, DELETE and expired auth')

        chrome.call('Page.navigate',url='http://127.0.0.1:8769/login.html')
        chrome.wait("typeof lang === 'function' && document.querySelector('#login_btn')?.textContent === lang('login')")
        chrome.js("document.querySelector('#lgpsw').value='fixture-only'; document.querySelector('#login_btn').click()")
        chrome.wait("location.pathname === '/index.html' || location.pathname === '/modes.html'")
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/modes.html')
        chrome.wait("document.querySelector('#modes button')?.disabled === true")
        chrome.js("document.querySelector('#lightPower').click()")
        chrome.wait("document.querySelector('#modes button:nth-child(2)')?.disabled === false")
        chrome.js("document.querySelector('#modes button:nth-child(2)').click()")
        for _ in range(30):
            if Stand.light == 'ON' and Stand.effect == 1:
                break
            time.sleep(.1)
        assert Stand.light == 'ON' and Stand.effect == 1
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/upgrade.html')
        chrome.wait("document.querySelector('#btn_upld')?.disabled === true")
        chrome.js("""(() => {
            const input = document.querySelector('#newfile');
            const carrier = new DataTransfer();
            carrier.items.add(new File([new Uint8Array([0xe9])], 'test.bin'));
            input.files = carrier.files; file_change();
        })()""")
        assert chrome.js("document.querySelector('#btn_upld').disabled === false")
        print('PASS Chromium login, power, effect selection, OTA file validation without upload')
    finally:
        chrome.ws.close()
        server.shutdown()


if __name__ == '__main__':
    main()
,
            registry, re.MULTILINE):
        assert int(mode_id) == len(names)
        names.append(json.loads(en if locale == 'en' else ru))
        dimensions.append(2 if kind == 'SPATIAL_MODE' else 1)
    return dict(names=names, dimensions=dimensions)


def sample_map():
    data = bytearray(struct.pack('<4H', 1, 128, 32, 24) + bytes(272))
    for i in range(64):
        angle = math.tau * i / 64
        x = round(15.5 + 0.72 * 16 * math.sin(angle)**3)
        y = round(11 - 0.57 * (13 * math.cos(angle) - 5 * math.cos(2 * angle) - 2 * math.cos(3 * angle) - math.cos(4 * angle)))
        data[8 + 2*i:10 + 2*i] = bytes((x, y))
        data[264 + i//8] |= 1 << (i % 8)
    return bytes(data)


class Stand(BaseHTTPRequestHandler):
    calls = []
    locale, count = 'ru', 128
    stored = sample_map()
    mode, selected, command = 'normal', -1, 0
    light, effect = 'OFF', 0
    fault = None
    schema = None

    def log_message(self, *_):
        pass

    def send(self, value=None, status=200, mime=None, gzip=False):
        binary = isinstance(value, bytes)
        data = value if binary else json.dumps(value).encode()
        self.send_response(status)
        self.send_header('Content-Type', mime or ('application/octet-stream' if binary else 'application/json'))
        self.send_header('Cache-Control', 'no-store')
        if gzip:
            self.send_header('Content-Encoding', 'gzip')
        self.end_headers()
        self.wfile.write(data)

    def request(self):
        cls = type(self)
        url = urlsplit(self.path)
        route = url.path.lstrip('/')
        body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        cls.calls.append((self.command, route, url.query, body))
        if cls.fault == 'auth' and (route in ('ledmap.json', 'ledmap.bin') or route.startswith('ledidentify')):
            self.send({},403)
        elif route == 'ledidentify.json':
            self.send(dict(device_count=cls.count,state=cls.mode,index=cls.selected,last_id=cls.command,
                           timeout_ms=30000,pending=False,last_result='ok',output_valid=True))
        elif route.startswith('ledidentify/'):
            command = route.split('/')[1]
            cls.command += 1
            cls.mode = 'selected' if command == 'select' else 'normal' if command == 'stop' else 'blackout'
            cls.selected = int(parse_qs(url.query)['index'][0]) if command == 'select' else -1
            self.send(dict(command_id=cls.command,result='ok'),504 if cls.fault == 'late' and command == 'select' else 200)
        elif route == 'ledmap.json':
            self.send(dict(stored='present' if cls.stored else 'absent',loaded=bool(cls.stored)),500 if cls.fault == 'read' else 200)
        elif route == 'ledmap.bin':
            if self.command == 'POST':
                assert self.headers.get('Content-Type') == 'application/octet-stream'
                cls.stored = body
                if cls.fault == 'write':
                    self.close_connection = True
                else:
                    self.send({'ok':True})
            elif self.command == 'DELETE':
                cls.stored = None
                self.send({'ok':True})
            elif cls.stored:
                self.send(cls.stored)
            else:
                self.send({},404)
        elif route == 'sett_mqtt.json':
            query = parse_qs(url.query)
            value = json.loads((root / route).read_bytes())
            value.update(profile='custom',username='rocket' if query.get('profile') == ['rocket'] else 'user',
                         host='broker.local',base_topic='test',client_id='',password_set=True,enabled=False)
            self.send(value)
        elif route == 'state.json':
            self.send(dict(state=cls.light,mode=cls.effect,color=[25,30,40],speed=100,brghtns=30))
        elif route == 'run':
            command = parse_qs(url.query)['cmd'][0]
            if command.startswith('setpower '):
                cls.light = command.split()[1]
            if command.startswith('setmode '):
                cls.effect = int(command.split()[1])
            self.send(b'OK', mime='text/plain')
        elif route.startswith('sett_') and self.command == 'POST':
            self.send(b'OK', mime='text/plain')
        elif route == 'sett_menu.json' and cls.schema is not None:
            self.send(cls.schema)
        elif (route := 'lang/' + cls.locale + '.lang' if route == 'lang/default.lang' else route) in assets:
            mime = 'application/json' if route.endswith('.lang') else mimetypes.guess_type(route)[0]
            self.send(assets[route],mime=mime,gzip=True)
        elif route and '..' not in pathlib.PurePosixPath(route).parts and (root / route).is_file():
            self.send((root / route).read_bytes(),mime=mimetypes.guess_type(route)[0])
        else:
            self.send({},404)

    do_GET = do_POST = do_DELETE = request


class Chrome:
    def __init__(self):
        port = int(os.environ.get('LED_MAP_CDP_PORT', '9338'))
        targets = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/json/list'))
        url = next(target['webSocketDebuggerUrl'] for target in targets if target['type'] == 'page')
        self.ws = websocket.create_connection(url, timeout=20, suppress_origin=True)
        self.id = 0

    def call(self, method, **params):
        self.id += 1
        self.ws.send(json.dumps(dict(id=self.id,method=method,params=params)))
        while True:
            response = json.loads(self.ws.recv())
            if response.get('id') == self.id:
                assert 'error' not in response, response
                return response['result']

    def js(self, expression):
        result = self.call('Runtime.evaluate',expression=expression,returnByValue=True,awaitPromise=True)
        assert 'exceptionDetails' not in result, result
        return result['result'].get('value')

    def wait(self, expression):
        for _ in range(60):
            if self.js(expression):
                return
            time.sleep(.1)
        raise AssertionError(expression)

    def click(self, action):
        self.js(f'document.querySelector(`[data-action="{action}"]`).click()')

    def tool(self, name):
        self.js(f"document.querySelector(`[data-tool=\"{name}\"]`).click()")

    def screenshot(self, name):
        bounds = self.call('Page.getLayoutMetrics')['cssContentSize']
        clip = dict(x=0,y=0,width=bounds['width'],height=bounds['height'],scale=1)
        data = self.call('Page.captureScreenshot', format='png',captureBeyondViewport=True,clip=clip)['data']
        (artifacts / name).write_bytes(base64.b64decode(data))

    def start(self, width):
        self.call('Emulation.setDeviceMetricsOverride',width=width,height=1000,deviceScaleFactor=1,mobile=width < 500)
        self.call('Page.navigate',url='http://127.0.0.1:8769/settings.html')
        self.wait("!!document.querySelector('[data-group=map_editor]')")
        self.js("window.confirm = () => true")

    def editor(self):
        self.js("document.querySelector('[data-group=map_editor]').click()")
        self.wait("location.pathname === '/ledmap.html' && document.querySelector('#ledMapView fieldset')?.disabled === false")
        self.js("window.confirm = () => true")

    def cell(self, x, y):
        return self.js(f"""(() => {{
            const r = document.querySelector('canvas').getBoundingClientRect();
            const w = +document.querySelector('[name=width]').value;
            const h = +document.querySelector('[name=height]').value;
            const s = Math.min((r.width-12)/w,(r.height-12)/h);
            return {{x:r.left + (r.width-w*s)/2 + ({x}+.5)*s,y:r.top + (r.height-h*s)/2 + ({y}+.5)*s}};
        }})()""")

    def tap(self, x, y):
        target = self.cell(x,y)
        self.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[target])
        self.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])

    def mouse(self, kind, x, y, button='left'):
        self.call('Input.dispatchMouseEvent',type=kind,button=button,clickCount=1,x=x,y=y)

    def assigned(self):
        return self.js("document.querySelector('[data-role=assigned]').textContent")

    def next_number(self):
        return self.js("document.querySelector('[name=next]').value")


def check_resize(chrome):
    stored = Stand.stored
    chrome.start(1280)
    chrome.editor()
    chrome.js("""(() => {
        const clipboard = Object.getOwnPropertyDescriptor(navigator,'clipboard');
        const createURL = URL.createObjectURL, click = HTMLAnchorElement.prototype.click;
        Object.defineProperty(navigator,'clipboard',{value:undefined,configurable:true});
        URL.createObjectURL = blob => { window.resizeExport = blob; return 'blob:resize-test'; };
        HTMLAnchorElement.prototype.click = function () {};
        const ctx = document.querySelector('canvas').getContext('2d');
        const lineTo = ctx.lineTo;
        window.gridEnds = [];
        ctx.lineTo = function (x,y) {
            if (this.strokeStyle === '#34586a') gridEnds.push([x,y]);
            return lineTo.call(this,x,y);
        };
        window.restoreResizeTest = () => {
            if (clipboard) Object.defineProperty(navigator,'clipboard',clipboard);
            else delete navigator.clipboard;
            URL.createObjectURL = createURL;
            HTMLAnchorElement.prototype.click = click;
            ctx.lineTo = lineTo;
        };
    })()""")

    def load(width, height, assignments):
        blob = bytearray(struct.pack('<4H',1,Stand.count,width,height) + bytes(2*Stand.count + (Stand.count+7)//8))
        for index,(x,y) in assignments.items():
            blob[8+2*index:10+2*index] = bytes((x,y))
            blob[8+2*Stand.count+index//8] |= 1 << (index%8)
        Stand.stored = bytes(blob)
        chrome.click('read')
        chrome.wait("!document.querySelector('#ledMapView fieldset').disabled")

    def change(field, value):
        chrome.js(f"""(() => {{
            const input = document.querySelector('[name={field}]');
            input.value = {json.dumps(value)};
            input.dispatchEvent(new Event('change',{{bubbles:true}}));
        }})()""")

    def expect(width, height, assignments, dirty):
        chrome.js("gridEnds.length = 0")
        chrome.click('fit')
        chrome.click('copy')
        text = chrome.js("document.querySelector('[name=json]').value")
        expected = [list(assignments[i]) if i in assignments else None for i in range(Stand.count)]
        draft = json.loads(text)
        assert (draft['width'],draft['height']) == (width,height), draft
        assert draft['points'] == expected
        assert chrome.js("['width','height'].map(name => +document.querySelector('[name='+name+']').value)") == [width,height]
        assert chrome.js("!document.querySelector('[data-role=draft]').hidden") == dirty
        chrome.click('export')
        binary = chrome.js("resizeExport.arrayBuffer().then(buffer => Array.from(new Uint8Array(buffer)))")
        assert struct.unpack_from('<4H',bytes(binary)) == (1,Stand.count,width,height)
        assert chrome.js(f"LedMap.decode(Uint8Array.from({binary})).points") == expected
        canvas = chrome.js("""(() => {
            const {width,height} = document.querySelector('canvas').getBoundingClientRect();
            return [width,height,Math.max(...gridEnds.map(p=>p[0])) - Math.min(...gridEnds.map(p=>p[0])),
                Math.max(...gridEnds.map(p=>p[1])) - Math.min(...gridEnds.map(p=>p[1]))];
        })()""")
        cell = min((canvas[0]-12)/width,(canvas[1]-12)/height)
        assert abs(canvas[2]-width*cell) < 0.1 and abs(canvas[3]-height*cell) < 0.1, canvas

    inner = {2:(0,0),17:(3,2)}
    edge = {2:(0,0),17:(8,3)}
    cases = [
        ('R-01',9,4,inner,'height','5',9,5),
        ('R-02',9,4,inner,'width','10',10,4),
        ('R-03',9,4,inner,'height','3',9,3),
        ('R-04',9,4,inner,'width','8',8,4),
        ('R-05',9,4,edge,'height','3',9,4),
        ('R-06',9,4,edge,'width','8',9,4),
        ('R-07',1,1,{17:(0,0)},'height','256',1,256),
        ('R-08',1,1,{17:(0,0)},'width','256',256,1),
    ]
    try:
        for case,w,h,assignments,field,value,new_w,new_h in cases:
            load(w,h,assignments)
            change(field,value)
            try:
                expect(new_w,new_h,assignments,(w,h)!=(new_w,new_h))
            except AssertionError as error:
                raise AssertionError(f'{case}: expected {new_w}x{new_h}: {error}') from error
            print(f'PASS {case} {new_w}x{new_h}')
        load(9,4,inner)
        change('height','5')
        expect(9,5,inner,True)
        chrome.click('undo')
        expect(9,4,inner,False)
        chrome.click('redo')
        expect(9,5,inner,True)
        print('PASS R-09 resize undo/redo')
        load(9,4,inner)
        for field in ('width','height'):
            for value in ('','0','-1','257','3.5'):
                change(field,value)
                expect(9,4,inner,False)
        print('PASS invalid and empty dimension fields')
    finally:
        chrome.js("restoreResizeTest()")
        Stand.stored = stored
        chrome.click('read')
        chrome.wait("!document.querySelector('#ledMapView fieldset').disabled")


def main():
    artifacts.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer(('127.0.0.1',8769),Stand)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    chrome = Chrome()
    try:
        check_resize(chrome)
        if os.environ.get('LED_MAP_RESIZE_ONLY'):
            return
        layouts = [(locale,width) for locale in ('ru','en') for width in (320,360,390,600)]
        for locale,width in layouts + [('en',1280)]:
            print(f'Checking {locale} at {width}px', flush=True)
            Stand.locale = locale
            Stand.calls.clear()
            chrome.start(width)
            assert chrome.js("document.querySelector('#menuList nav a[href=\"settings.html\"]') !== null")
            assert not any(route.startswith(('ledmap.', 'ledidentify')) for _,route,_,_ in Stand.calls[-7:])
            assert chrome.js("""(() => {
                const link = document.querySelector('[data-group=map_editor] strong');
                const heading = document.querySelector('#settingsList summary');
                return Math.abs(link.getBoundingClientRect().left -
                    heading.getBoundingClientRect().left - parseFloat(getComputedStyle(heading).paddingLeft)) < 1;
            })()""")
            if width == 390:
                chrome.screenshot(f'settings-{locale}-390.png')
            chrome.editor()
            assert chrome.js("document.querySelector('#menuList').hidden && document.querySelector('#ledMapView').hidden === false")
            assert chrome.js("document.documentElement.scrollWidth <= innerWidth")
            assert chrome.js("document.querySelector('#ledMapView').scrollWidth <= document.querySelector('#ledMapView').clientWidth")
            assert chrome.js("""[...document.querySelectorAll('.map-tools button span')].every(label => {
                const text = document.createRange();
                text.selectNodeContents(label);
                return text.getClientRects().length === 1 &&
                    text.getBoundingClientRect().width <= label.closest('button').clientWidth;
            })""")
            assert chrome.js("""(() => {
                const count = document.querySelector('[data-role=assigned]');
                const text = document.createRange();
                text.selectNodeContents(count);
                return text.getClientRects().length === 1;
            })()""")
            if width <= 360:
                assert chrome.js("""(() => {
                    const button = action => document.querySelector('[data-action=' + action + ']').getBoundingClientRect();
                    return button('identify').top === button('zoom-out').top && button('fit').top > button('identify').top;
                })()""")
            chrome.screenshot(f'editor-{locale}-{width}.png')
            if width == 390 and locale == 'ru':
                assert chrome.js("document.querySelector('[data-tool=select]').getAttribute('aria-pressed') === 'true'")
                chrome.tap(15,10)
                assert chrome.assigned().endswith('64 / 128')
                chrome.screenshot('cell-empty-ru-390.png')
                chrome.click('cell-add')
                chrome.click('cell-add')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 2")
                chrome.click('cell-remove')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 1")
                chrome.click('undo')
                assert chrome.js("document.querySelectorAll('[data-cell-index]').length === 2")
                for _ in range(7):
                    chrome.click('zoom-in')
                chrome.screenshot('cell-multiple-ru-390.png')
                chrome.click('fit')
                chrome.click('cell-find')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'selected'")
                chrome.screenshot('identify-ru-390.png')
                chrome.click('blackout')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'blackout'")
                chrome.click('identify')
                chrome.wait("document.querySelector('[data-role=identify-bar]').dataset.state === 'normal'")
                chrome.click('zoom-in')
                chrome.click('zoom-in')
                chrome.click('hand')
                center = chrome.js("(() => {const r=document.querySelector('canvas').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()")
                moved = dict(x=center['x'] + 30,y=center['y'])
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[center])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',touchPoints=[moved])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                assert chrome.assigned().endswith('66 / 128')
                assert chrome.js("!document.querySelector('[data-role=cell]').hidden")
                chrome.click('hand')
                chrome.click('fit')
                assert chrome.js("document.querySelector('[data-role=zoom]').textContent === '100%'")
                chrome.tool('pencil')
                chrome.click('new')
                assert chrome.assigned().endswith('0 / 128')
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[name=next]').value === '2'")
                assert '1 / 128' in chrome.assigned()
                chrome.tool('eraser')                 # finger erases with the active tool
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('0 / 128')")
                assert chrome.next_number() == '2'    # erase never moves the cursor
                chrome.click('undo')                  # one stroke is one undo entry
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('1 / 128')")
                chrome.click('redo')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('0 / 128')")
                chrome.tool('pencil')
                assert chrome.next_number() == '1'
                # A second stroke on the same cell assigns another LED.
                chrome.tap(0,0)                       # assign the next free number
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('1 / 128')")
                chrome.tap(0,0)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                # Two-finger pinch must not draw: a stroke begun by the first finger is cancelled.
                chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[chrome.cell(3,3)])
                chrome.call('Input.dispatchTouchEvent',type='touchStart',
                            touchPoints=[chrome.cell(3,3),chrome.cell(9,6)])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',
                            touchPoints=[dict(x=chrome.cell(3,3)['x']-10,y=chrome.cell(3,3)['y']-6),
                                         dict(x=chrome.cell(9,6)['x']+10,y=chrome.cell(9,6)['y']+6)])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert '2 / 128' in chrome.assigned()  # the pinch drew and erased nothing
                assert chrome.next_number() == '3'     # the cancelled stroke spent nothing
                # Two-finger zoom changes the canvas picture.
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                chrome.call('Input.dispatchTouchEvent',type='touchStart',
                            touchPoints=[chrome.cell(2,2),chrome.cell(10,6)])
                chrome.call('Input.dispatchTouchEvent',type='touchMove',
                            touchPoints=[dict(x=chrome.cell(2,2)['x']-20,y=chrome.cell(2,2)['y']-10),
                                         dict(x=chrome.cell(10,6)['x']+20,y=chrome.cell(10,6)['y']+10)])
                chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                chrome.click('back')
                chrome.wait("document.querySelector('#ledMapView dialog').open")
                chrome.click('leave-cancel')
                assert chrome.js("!document.querySelector('#ledMapView').hidden")
                chrome.click('read')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('64 / 128')")
            if width == 1280:
                # Mouse: drag with either tool, wheel zooms, middle button pans.
                chrome.tool('pencil')
                chrome.click('new')
                target = chrome.cell(0,0)
                chrome.mouse('mousePressed',**target)
                point = chrome.cell(2,0)
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='left',buttons=1,x=point['x'],y=point['y'])
                chrome.mouse('mouseReleased',**chrome.cell(3,0))
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('4 / 128')")
                assert chrome.next_number() == '5'
                chrome.js("const next = document.querySelector('[name=next]'); next.value = '12'; next.dispatchEvent(new Event('change', {bubbles:true}))")
                assert chrome.next_number() == '12'
                chrome.tool('pencil')
                assert chrome.next_number() == '5'
                chrome.mouse('mousePressed',**chrome.cell(3,0))
                chrome.mouse('mouseReleased',**chrome.cell(3,0))
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('5 / 128')")
                chrome.tool('eraser')
                target = chrome.cell(3,0)
                chrome.mouse('mousePressed',**target)
                point = chrome.cell(1,1)
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='left',buttons=1,x=point['x'],y=point['y'])
                chrome.mouse('mouseReleased',**point)
                # The composite cell erases both its LEDs; the path frees (2,0); (0,0) and (1,0) survive.
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                before = chrome.js("document.querySelector('canvas').toDataURL()")
                point = chrome.js("(() => {const r=document.querySelector('canvas').getBoundingClientRect();return {x:r.left+r.width/2,y:r.top+r.height/2};})()")
                chrome.call('Input.dispatchMouseEvent',type='mouseWheel',x=point['x'],y=point['y'],deltaX=0,deltaY=-120)
                assert chrome.js("document.querySelector('canvas').toDataURL()") != before
                chrome.call('Input.dispatchMouseEvent',type='mousePressed',button='middle',clickCount=1,x=point['x'],y=point['y'])
                chrome.call('Input.dispatchMouseEvent',type='mouseMoved',button='middle',buttons=4,x=point['x']+40,y=point['y']+20)
                chrome.call('Input.dispatchMouseEvent',type='mouseReleased',button='middle',x=point['x']+40,y=point['y']+20)
                # Range exhaustion: set the next number to the last one and use it.
                chrome.tool('pencil')
                chrome.js("const n=document.querySelector('[name=next]'); n.value='128'; n.dispatchEvent(new Event('change',{bubbles:true}));")
                assert chrome.next_number() == '128'
                chrome.tap(15,7)
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('3 / 128')")
                assert chrome.next_number() == ''      # exhausted, no wraparound
                chrome.tap(14,7)                       # further attempts stop numbering
                assert '3 / 128' in chrome.assigned()
                chrome.click('undo')
                chrome.wait("document.querySelector('[data-role=assigned]').textContent.includes('2 / 128')")
                assert chrome.next_number() == '128'
            if width == 390:
                chrome.js("document.querySelector('#ledMapView details').open=true")
            chrome.click('back')
            chrome.wait("location.pathname === '/settings.html' || document.querySelector('#ledMapView dialog')?.open")
            chrome.js("if (document.querySelector('#ledMapView dialog')?.open) document.querySelector('[data-action=leave-discard]').click()")
            chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        print('PASS Chromium RU/EN widths 320/360/390/600 and desktop, sequential pencil, eraser, undo/redo,'
              ' composite, pinch cancel, pinch zoom, mouse drag/erase/wheel/pan, exhaustion')

        chrome.editor()
        chrome.tool('pencil')
        chrome.click('identify')
        chrome.wait("document.querySelector('[data-role=identify]').textContent.includes('· 1')")
        Stand.fault = 'late'
        target = chrome.cell(0,0)               # far corner of the heart fixture: empty
        chrome.call('Input.dispatchTouchEvent',type='touchStart',touchPoints=[target])
        chrome.call('Input.dispatchTouchEvent',type='touchEnd',touchPoints=[])
        chrome.wait("document.querySelector('[data-role=identify]').textContent.includes('· 65')")
        chrome.click('blackout')
        chrome.wait("document.querySelector('[data-role=identify]').textContent === lang('map_identify_blackout')")
        Stand.fault = None
        chrome.click('new')
        chrome.js("""(() => {
            const input = document.querySelector('[name=import]');
            const carrier = new DataTransfer();
            carrier.items.add(new File([LedMap.encode(LedMap.generate(128,16,8,'rect','row'))], 'map.bin'));
            input.files = carrier.files; input.dispatchEvent(new Event('change',{bubbles:true}));
        })()""")
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_import_ready')")
        chrome.click('preview')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_preview')")
        chrome.click('generate')
        chrome.js("Object.defineProperty(navigator,'clipboard',{value:undefined,configurable:true})")
        chrome.click('copy')
        assert chrome.js("JSON.parse(document.querySelector('[name=json]').value).points.length") == 128
        chrome.call('Page.setDownloadBehavior',behavior='allow',downloadPath=str(artifacts.resolve()))
        chrome.click('export')
        for _ in range(40):
            if (artifacts / 'ledmap.bin').exists():
                break
            time.sleep(.1)
        assert (artifacts / 'ledmap.bin').stat().st_size == 280
        assert not any(method in ('POST','DELETE') and route == 'ledmap.bin' for method,route,_,_ in Stand.calls)
        Stand.fault = 'write'
        chrome.click('save')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_write_matches')")
        assert not chrome.js("document.querySelector('#ledMapView').hidden")
        Stand.fault = None
        chrome.click('save')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_saved')")
        chrome.click('delete')
        chrome.wait("document.querySelector('[data-role=notice]')?.textContent === lang('map_deleted')")
        assert Stand.stored is None and Stand.mode == 'normal'
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = 'auth'
        chrome.js("document.querySelector('[data-group=map_editor]').click()")
        chrome.wait("document.querySelector('[data-role=notice]') && document.querySelector('[data-role=notice]').textContent === lang('map_session')")
        assert chrome.js("document.querySelector('#ledMapView fieldset').disabled")
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = 'read'
        chrome.js("document.querySelector('[data-group=map_editor]').click()")
        chrome.wait("document.querySelector('[data-role=notice]') && document.querySelector('[data-role=notice]').textContent === lang('map_read_error')")
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        Stand.fault = None
        Stand.stored = struct.pack('<4H',1,1,1,1) + bytes([0,0,1])
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/ledmap.html')
        chrome.wait("document.querySelector('#ledMapView fieldset')?.disabled === false")
        assert chrome.js("document.querySelector('[data-role=notice]')?.textContent === lang('map_incompatible')")
        assert len(Stand.stored) == 11
        chrome.click('cancel')
        chrome.wait("location.pathname === '/settings.html' && !!document.querySelector('[data-group=map_editor]')")
        print('PASS Chromium IDENTIFY with renumbered selection, simulated late acknowledgement,'
              ' draft-only edits, lost POST reply, DELETE and expired auth')

        chrome.call('Page.navigate',url='http://127.0.0.1:8769/login.html')
        chrome.wait("typeof lang === 'function' && document.querySelector('#login_btn')?.textContent === lang('login')")
        chrome.js("document.querySelector('#lgpsw').value='fixture-only'; document.querySelector('#login_btn').click()")
        chrome.wait("location.pathname === '/index.html' || location.pathname === '/modes.html'")
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/modes.html')
        chrome.wait("document.querySelector('#modes button')?.disabled === true")
        chrome.js("document.querySelector('#lightPower').click()")
        chrome.wait("document.querySelector('#modes button:nth-child(2)')?.disabled === false")
        chrome.js("document.querySelector('#modes button:nth-child(2)').click()")
        for _ in range(30):
            if Stand.light == 'ON' and Stand.effect == 1:
                break
            time.sleep(.1)
        assert Stand.light == 'ON' and Stand.effect == 1
        chrome.call('Page.navigate',url='http://127.0.0.1:8769/upgrade.html')
        chrome.wait("document.querySelector('#btn_upld')?.disabled === true")
        chrome.js("""(() => {
            const input = document.querySelector('#newfile');
            const carrier = new DataTransfer();
            carrier.items.add(new File([new Uint8Array([0xe9])], 'test.bin'));
            input.files = carrier.files; file_change();
        })()""")
        assert chrome.js("document.querySelector('#btn_upld').disabled === false")
        print('PASS Chromium login, power, effect selection, OTA file validation without upload')
    finally:
        chrome.ws.close()
        server.shutdown()


if __name__ == '__main__':
    main()
