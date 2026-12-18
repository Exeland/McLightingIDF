import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import test from 'node:test';
import { runInNewContext } from 'node:vm';

const archive = process.env.AUDIO_WEBVIEW_ARCHIVE ??
  fileURLToPath(new URL('../../AUDIO-001B-WebView.zip', import.meta.url));
const packagedAsset = name => execFileSync('tar', ['-xOf', archive, 'assets/audio/' + name], { encoding: 'utf8' });

test('packaged WebView page registers its bridge and starts the monitor', async () => {
  const html = packagedAsset('index.html');
  const scripts = [...html.matchAll(/<script\s+src="([^"]+)"\s*><\/script>/g)];
  assert.deepEqual(scripts.map(match => match[1]), ['monitor.js']);

  const elements = new Map(Array.from(html.matchAll(/id="([^"]+)"/g), ([, id]) => [id, {}]));
  const frames = [];
  if (elements.has('modSwatch')) elements.get('modSwatch').style = {};
  const listeners = new Map();
  let requests = 0;
  let draws = 0;
  for (const id of ['wave', 'spectrum']) {
    elements.get(id).getContext = () => ({ clearRect() { draws++; } });
  }
  const form = { requestSubmit() { form.onsubmit({ preventDefault() {} }); } };
  const page = {
    addEventListener(type, handler) { listeners.set(type, handler); },
    document: {
      getElementById: id => elements.get(id),
      querySelector: selector => selector === 'form' ? form : null
    },
    requestAnimationFrame: callback => frames.push(callback),
    performance, setTimeout, clearTimeout, AbortController,
    fetch: async (path, request) => {
      assert.equal(path, '/audio/v1/frames');
      assert.equal(request.headers['X-Audio-Token'], 'test-token');
      requests++;
      return new Response(null, { headers: {
        'Content-Type': 'application/octet-stream',
        'X-Audio-Version': '1',
        'X-Audio-Revision': '1',
        'X-Audio-State': 'STOPPED',
        'X-Audio-Session': '',
        'X-Audio-Source': 'none',
        'X-Audio-Dropped': '0',
        'X-Audio-Delivered': '0',
        'X-Audio-Capture-Loss': 'none'
      } });
    }
  };
  page.window = page;

  const name = scripts[0][1];
  runInNewContext(packagedAsset(name), page, { filename: name });
  assert.equal(typeof page.startAudioMonitor, 'function');
  assert.equal(typeof listeners.get('pagehide'), 'function');
  assert.equal(frames.length, 1);

  try {
    page.startAudioMonitor('test-token');
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(requests, 1);
    frames.shift()(performance.now());
    assert.match(elements.get('stats').textContent, /Android · STOPPED/);
    assert.equal(elements.get('error').textContent, '');
    assert.equal(draws, 2);
    if (elements.has('modOutput')) assert.match(elements.get('modOutput').textContent, /Яркость —/);
    assert.equal(frames.length, 1, 'render schedules the next update');
  } finally {
    listeners.get('pagehide')();
  }
});

