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
# Match only brace-initialized arrays. URL strings and other metadata can
# have exactly the same declaration prefix, but are not embedded payloads.
DECL_PREFIX = (r'(?<![A-Za-z0-9_])const\s+char\s+(?P<name>[A-Za-z_]\w*)'
               r'\s*\[\s*\]\s+ICACHE_RODATA_ATTR\s*=\s*')
PAYLOAD = re.compile(
    r'(?P<prefix>' + DECL_PREFIX + r')\{(?P<body>[^{}]*)\}(?P<end>\s*;)',
    re.ASCII
)
DECLARATION = re.compile(DECL_PREFIX, re.ASCII)
C_LEXICAL = re.compile(r'/\*.*?\*/|//[^\r\n]*|"(?:\\.|[^"\\])*"|'
                       r"'(?:\\.|[^'\\])*'", re.DOTALL)
BYTE_LIST = re.compile(r'\s*(?:0[xX][0-9a-fA-F]{1,2}\s*(?:,\s*0[xX][0-9a-fA-F]{1,2}\s*)*,?)?\s*\Z')
JSON_TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|[ \t\r\n]+', re.DOTALL)


def gzip_bytes(content):
    # No original filename, timestamp or platform-dependent OS header.
    output = io.BytesIO()
    with gzip.GzipFile(filename='', mode='wb', fileobj=output,
                       compresslevel=9, mtime=0) as stream:
        stream.write(content)
    return output.getvalue()


def c_array_body(data, newline):
    rows = (', '.join(f'0x{byte:02x}' for byte in data[i:i + 16])
            for i in range(0, len(data), 16))
    return newline + (',' + newline).join('    ' + row for row in rows) + newline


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


def mask_header(text):
    """Hide comments and literals without changing offsets or line numbers.

    Literals become non-whitespace so they cannot pass byte-list validation.
    Comments become whitespace, allowing comments within array initializers.
    """
    def mask(match):
        token = match[0]
        replacement = ' ' if token.startswith('/') else '@'
        return ''.join(c if c in '\r\n' else replacement for c in token)

    return C_LEXICAL.sub(mask, text)


def inspect_header(text):
    masked = mask_header(text)
    matches = []
    metadata = []
    for decl in DECLARATION.finditer(masked):
        name = decl['name']
        line = text.count('\n', 0, decl.start()) + 1
        pos = decl.end()
        if pos >= len(masked) or masked[pos] in ';}':
            raise ValueError(f'Missing initializer for {name} at webfiles.h:{line}')
        if masked[pos] != '{':
            # The legacy converter did not replace string/macro initializers.
            metadata.append((name, line))
            continue
        match = PAYLOAD.match(masked, decl.start())
        if match is None:
            raise ValueError(f'Malformed payload {name} at webfiles.h:{line}: '
                             'expected a byte initializer ending in };')
        if not BYTE_LIST.fullmatch(match['body']):
            raise ValueError(f'Unsupported array initializer: {name} at webfiles.h:{line}')
        matches.append(match)
    names = [m['name'] for m in matches]
    if not names:
        raise ValueError('No embedded payloads found in webfiles.h')
    if len(set(names)) != len(names):
        raise ValueError('Duplicate payload declarations in webfiles.h')
    if set(names).intersection(name for name, _ in metadata):
        raise ValueError('Duplicate payload and metadata declarations in webfiles.h')
    return matches, metadata


def parse_header(text):
    matches, _ = inspect_header(text)
    return [m['name'] for m in matches]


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


def compress_asset(path, minifiers):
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
    header = component / 'webfiles.h'
    output = component / 'data' / 'web'
    if header.is_symlink():
        raise ValueError(f'Header must not be a symlink: {header}')
    original = header.read_bytes().decode('utf-8')
    newline = '\r\n' if '\r\n' in original else '\n'
    matches, metadata = inspect_header(original)
    names = [m['name'] for m in matches]
    assets = find_assets(root)
    for name, line in metadata:
        if name in assets:
            raise ValueError(f'Asset {name} at webfiles.h:{line} has a non-byte initializer; '
                             'refusing to skip an existing asset')
    if metadata:
        print('  Preserving non-payload declarations: ' + ', '.join(
            f'{name} (line {line})' for name, line in metadata))
    missing = [name for name in names if name not in assets or not assets[name][0].is_file()]
    if missing:
        raise ValueError('Missing web assets for header symbols: ' + ', '.join(missing))
    minifiers = load_minifiers() if minify else {}
    selected = list(assets) if all_assets else names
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
        payloads[name] = compress_asset(source, minifiers)
        outputs[dest] = payloads[name]
        print(f'  {name:24s} {source.stat().st_size:7d} -> {len(payloads[name]):6d} B gzip')
    # Use offsets in the original text so declarations, comments outside the
    # initializers, route macros and whitespace remain byte-for-byte identical.
    parts = []
    cursor = 0
    for match in matches:
        start, end = match.span('body')
        parts.extend((original[cursor:start], c_array_body(payloads[match['name']], newline)))
        cursor = end
    parts.append(original[cursor:])
    updated = ''.join(parts).encode('utf-8')
    outputs[header] = updated  # Publish the firmware header last.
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
        print('  Not embedded in header: ' + ', '.join(ignored))
    if output.is_dir():
        stale = sorted(path.relative_to(output).as_posix() for path in output.rglob('*.gz')
                       if path.is_file() and path not in outputs)
        if stale:
            print('  Existing unselected gzip files (not deleted): ' + ', '.join(stale))
    print(f'Embedded: {len(names)} assets, {sum(len(payloads[n]) for n in names)} B gzip; '
          f'{len(changed)} output file(s) ' + ('outdated' if check else 'updated'))
    return 1 if check and changed else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description='Pack McLightingIDF web assets into webfiles.h')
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
