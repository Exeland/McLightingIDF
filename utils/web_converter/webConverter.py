#!/usr/bin/env python3
# -*- coding: utf-8 -*-
#
# File: webConverter.py
# Description: Web resource compression and C source generation.
#
# Original author: xdavidhu
# Modified by: K. V. Nikitin (Exeland Labs)
#
# Copyright (c) 2026 K. V. Nikitin
# Contact: exeland86@gmail.com
# Website: https://exeland.ru
#
# Last modified: 2026-12-01

import argparse
import gzip
import io
import json
import os
import re
import stat
import sys
import tempfile
from pathlib import Path


# Preserve the legacy output layout and C symbol names.
ASSET_DIRS = {
    '.html': '', '.css': '', '.js': 'js', '.json': 'json',
    '.lang': 'lang', '.png': 'images', '.ico': 'images',
}
IDENTIFIER = re.compile(r'[A-Za-z_][A-Za-z0-9_]*\Z')
# Static routes in webfiles.h and the two runtime-selected languages.
EMBEDDED_ASSETS = (
    'abouthtml', 'indexhtml', 'loginhtml', 'modeshtml', 'settingshtml', 'ledmaphtml',
    'upgradehtml', 'wheelhtml', 'stylecss', 'controljs', 'modesjs',
    'settingsjs', 'ledmapjs', 'sitejs', 'upgradejs', 'wheeljs', 'sett_menujson',
    'enlang', 'rulang',
)
# Keep a single firmware route for LED Map. Order files by their dependencies.
LEDMAP_SOURCES = (
    'ledmap_modeljs', 'ledmap_canvasjs', 'ledmap_httpjs',
    'ledmap_registrationjs', 'ledmap_scanjs', 'ledmap_camerajs', 'ledmapjs',
)
JSON_TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|[ \t\r\n]+', re.DOTALL)


def gzip_bytes(content):
    # No original filename, timestamp or platform-dependent OS header.
    output = io.BytesIO()
    with gzip.GzipFile(filename='', mode='wb', fileobj=output,
                       compresslevel=9, mtime=0) as stream:
        stream.write(content)
    return output.getvalue()


def reject_constant(value):
    raise ValueError(f'non-JSON constant: {value}')


def compact_json(content):
    text = content.decode('utf-8')
    # Validate without changing numeric tokens, escape sequences or key order.
    json.loads(text, parse_constant=reject_constant)
    return JSON_TOKEN.sub(lambda m: m[0] if m[0].startswith('"') else '', text).encode('utf-8')


def is_relative_to(path, parent):
    """Path containment, compatible with Python 3.6+ (also on Windows)."""
    try:
        path.relative_to(parent)
    except ValueError:
        return False
    return True


def find_assets(root):
    source = root / 'web_interface'
    if not source.is_dir():
        raise ValueError(f'Missing web directory: {source}')
    source_resolved = source.resolve()
    assets = {}
    # Prune hidden and generated directories before scanning their contents.
    # Editor configuration (e.g. .vscode/settings.json) is not a web asset.
    for directory, dirs, files in os.walk(str(source), followlinks=False):
        dirs[:] = sorted(name for name in dirs
                         if not name.startswith('.') and name.lower() != 'compressed')
        for filename in sorted(files):
            if filename.startswith('.'):
                continue
            path = Path(directory) / filename
            relative = path.relative_to(source)
            suffix = path.suffix.lower()
            if suffix not in ASSET_DIRS or not path.is_file():
                continue
            if path.is_symlink() or not is_relative_to(path.resolve(), source_resolved):
                raise ValueError(f'External/symlink asset is not supported: {path}')
            name = path.name.replace('.', '')
            if not IDENTIFIER.fullmatch(name):
                raise ValueError(f'Invalid legacy C symbol {name!r}: {relative}')
            if name in assets:
                raise ValueError(f'Duplicate C symbol {name}: {assets[name][0]} and {path}')
            assets[name] = (path, Path(ASSET_DIRS[suffix]) / (path.name + '.gz'))
    if 'LICENSE' in assets:
        raise ValueError('Asset symbol LICENSE conflicts with repository LICENSE')
    assets['LICENSE'] = (root / 'LICENSE', Path('LICENSE.gz'))
    return assets


def load_minifiers():
    dependencies = Path(__file__).resolve().with_name('.deps')
    if dependencies.is_dir():
        sys.path.insert(0, str(dependencies))
    try:
        from css_html_js_minify.minify import (process_single_html_file,
                                               process_single_css_file)
    except ImportError as error:
        raise ValueError(
            f'Cannot load optional minifier: {error}. Install the repository '
            'requirements into utils/web_converter/.deps, or omit --minify.'
        ) from error
    return {'.html': process_single_html_file, '.css': process_single_css_file}


def compress_asset(path, minifiers, content=None):
    if content is None:
        content = path.read_bytes()
    suffix = path.suffix.lower()
    if suffix in ('.json', '.lang'):
        try:
            content = compact_json(content)
        except (ValueError, UnicodeError) as error:
            raise ValueError(f'Invalid JSON in {path}: {error}') from error
    elif suffix in ('.html', '.css', '.js'):
        content.decode('utf-8')  # Fail on invalid source encoding.
    compressed = gzip_bytes(content)
    if suffix in minifiers:
        # Never allow the external tool to modify the original web source.
        with tempfile.TemporaryDirectory(prefix='web-minify-') as tmp:
            original = Path(tmp) / path.name
            result = Path(tmp) / ('minified' + suffix)
            original.write_bytes(content)
            minifiers[suffix](str(original), output_path=str(result))
            candidate = gzip_bytes(result.read_bytes())
            if len(candidate) < len(compressed):
                compressed = candidate
    return compressed


def atomic_write(path, data):
    if path.exists() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temp_name = tempfile.mkstemp(prefix='.' + path.name + '.', dir=path.parent)
    temp = Path(temp_name)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
        if path.exists():
            os.chmod(temp, stat.S_IMODE(path.stat().st_mode))
        os.replace(temp, path)
    finally:
        try:
            temp.unlink()
        except FileNotFoundError:
            pass
    return True


def convert(root, minify=False, all_assets=False, check=False):
    component = root / 'user_components' / 'http_app'
    header = component / 'web_assets.h'
    binary = component / 'web_assets.bin'
    output = component / 'data' / 'web'
    if header.is_symlink() or binary.is_symlink():
        raise ValueError('Embedded output must not be a symlink')
    names = EMBEDDED_ASSETS
    assets = find_assets(root)
    required = names + LEDMAP_SOURCES[:-1]
    missing = [name for name in required if name not in assets or not assets[name][0].is_file()]
    if missing:
        raise ValueError('Missing embedded web assets: ' + ', '.join(missing))
    minifiers = load_minifiers() if minify else {}
    selected = [name for name in assets if name not in LEDMAP_SOURCES[:-1]] if all_assets else names
    payloads = {}
    outputs = {}
    # Preflight all inputs and build every payload before touching output files.
    output_resolved = output.resolve()
    for name in selected:
        source, relative = assets[name]
        dest = output / relative
        if dest.is_symlink() or not is_relative_to(dest.resolve(), output_resolved):
            raise ValueError(f'Unsafe output path: {dest}')
        if dest in outputs:
            raise ValueError(f'Duplicate output path: {dest}')
        content = None
        if name == 'ledmapjs':
            content = b'\n'.join(assets[part][0].read_bytes() for part in LEDMAP_SOURCES)
        elif name == 'sett_menujson':
            config = root / 'user_components/ws2812/ws2812_config.h'
            limit = re.search(r'^#define WS2812_MAX_LEDS (\d+)U?$',
                              config.read_text(encoding='ascii'), re.MULTILINE)
            if not limit:
                raise ValueError(f'Missing WS2812_MAX_LEDS in {config}')
            schema = json.loads(source.read_bytes())
            field = next((field for field in schema['sys'] if field['id'] == 'led_cnt'), None)
            if field is None or field.get('max') != 'WS2812_MAX_LEDS':
                raise ValueError('Missing WS2812_MAX_LEDS reference in settings schema')
            field['max'] = int(limit[1])
            content = json.dumps(schema, ensure_ascii=False).encode('utf-8')
        payloads[name] = compress_asset(source, minifiers, content)
        outputs[dest] = payloads[name]
        print(f'  {name:24s} {source.stat().st_size:7d} -> {len(payloads[name]):6d} B gzip')
    blob = bytearray()
    index = [
        '/*',
        ' * @FilePath: web_assets.h',
        ' * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).',
        ' * @Author: Exeland (K. V. Nikitin)',
        ' * @Date: 2026-12-18',
        ' * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.',
        ' * @Contact: exeland86@gmail.com',
        ' */',
        '/* Generated by webConverter.py. Do not edit. */',
        '#pragma once',
        '',
        'extern const char web_assets_start[] asm("_binary_web_assets_bin_start");',
        '#define WEB_DATA(name) (web_assets_start + WEB_OFFSET_##name)',
        '#define WEB_SIZE(name) WEB_LENGTH_##name',
        '',
    ]
    if b'mclighting-native-status-ready' in gzip.decompress(payloads['sitejs']):
        index.append('#define WEB_NATIVE_STATUS_VERSION "1"')
    for name in names:
        payload = payloads[name]
        # Preserve the alignment of the former independent Flash arrays.
        blob.extend(bytes((-len(blob)) % 4))
        index.append(f'#define WEB_OFFSET_{name} {len(blob)}')
        index.append(f'#define WEB_LENGTH_{name} {len(payload)}')
        blob.extend(payload)
    outputs[binary] = bytes(blob)
    outputs[header] = ('\n'.join(index) + '\n').encode('ascii')
    changed = [path for path, data in outputs.items()
               if not path.is_file() or path.read_bytes() != data]
    if check:
        for path in changed:
            print(f'  OUTDATED: {path.relative_to(root)}')
    else:
        for path in changed:
            atomic_write(path, outputs[path])
    ignored = sorted(set(assets) - set(names))
    if ignored:
        print('  Not embedded in bundle: ' + ', '.join(ignored))
    if output.is_dir():
        stale = sorted(path.relative_to(output).as_posix() for path in output.rglob('*.gz')
                       if path.is_file() and path not in outputs)
        if stale:
            print('  Existing unselected gzip files (not deleted): ' + ', '.join(stale))
    print(f'Embedded: {len(names)} assets, {len(blob)} B including alignment; '
          f'{len(changed)} output file(s) ' + ('outdated' if check else 'updated'))
    return 1 if check and changed else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description='Pack McLightingIDF web assets into web_assets.bin and web_assets.h')
    parser.add_argument('--repopath', type=Path, default=Path(__file__).resolve().parents[2],
                        help='repository root (default: relative to installed script)')
    parser.add_argument('--minify', action='store_true',
                        help='enable optional legacy HTML/CSS minifier')
    parser.add_argument('--all-assets', action='store_true',
                        help='also produce gzip files for assets not embedded in webfiles.h')
    parser.add_argument('--check', action='store_true', help='check generated files without writing')
    args = parser.parse_args(argv)
    try:
        return convert(args.repopath.resolve(), args.minify, args.all_assets, args.check)
    except (OSError, ValueError, UnicodeError) as error:
        print(f'webConverter: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
