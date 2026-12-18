import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { join } from 'node:path';

const output = process.argv[2];
if (!output) throw Error('Specify an output directory for the Android debug assets');
const source = name => readFile(new URL(name, import.meta.url), 'utf8');
const parts = await Promise.all(['protocol', 'websocket', 'receiver', 'appassets', 'analyzer', 'modulator', 'test']
  .map(name => source('audio_' + name + '.mjs')));
const js = parts.map(part => part.replace(/^\uFEFF/, '')
  .replace(/^import .*;\r?\n/gm, '').replace(/^export /gm, '')).join('\n');
const css = await source('audio_test.css');
const html = (await source('audio_test.html'))
  .replace(/<!-- LOCAL-LAB-START -->[\s\S]*?<!-- LOCAL-LAB-END -->\r?\n/, '')
  .replace(/<script type="module" src="audio_local_lab\.mjs"><\/script>\r?\n/, '')
  .replace('<link rel="stylesheet" href="audio_test.css">', '<style>\n' + css + '</style>')
  .replace('<script type="module" src="audio_test.mjs"></script>', '<script src="monitor.js"></script>')
  .replace('<title>', '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; script-src \'self\'; connect-src \'self\'; style-src \'unsafe-inline\'; base-uri \'none\'; form-action \'none\'">\n<title>')
  .replace('<option value="mock">Mock WebSocket</option>', '')
  .replace('<option value="android">', '<option value="android" selected>');
await mkdir(output, { recursive: true });
await Promise.all([
  writeFile(join(output, 'index.html'), html),
  writeFile(join(output, 'monitor.js'), "'use strict';\n{\n" + js + '\n}\n')
]);
