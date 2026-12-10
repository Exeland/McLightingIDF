"""Run the production JSON getter and HTTP JSON handler using an ESP8266 build."""
import json
import os
import re
import struct
import subprocess
import sys
from pathlib import Path


def descriptor(image):
    assert image[0] == 0xE9
    offset = 8  # ESP8266 image header
    for _ in range(min(image[1], 2)):
        _, length = struct.unpack_from('<II', image, offset)
        start = offset + 8
        offset = start + length
        assert offset <= len(image)
        if length >= 256 and struct.unpack_from('<I', image, start)[0] == 0xABCD5432:
            print(f'OTA app descriptor at 0x{start:x}', flush=True)
            return image[start:start + 256]
    raise AssertionError('No app descriptor in the first two segments')


def main():
    build = Path(sys.argv[1]).resolve()
    expected_version = sys.argv[2] if len(sys.argv) > 2 else Path('version.txt').read_text().strip()
    components = Path(os.environ['IDF_PATH']) / 'components'
    include = components / 'bootloader_support/include'
    esp_common = components / 'esp_common/include'
    out = Path('.scratch/fw-version-001/host').resolve()
    out.mkdir(parents=True, exist_ok=True)
    (out / 'freertos').mkdir(exist_ok=True)
    stubs = {
        'FreeRTOS.h': '#pragma once\n#include <stdint.h>\ntypedef uint32_t TickType_t;\n#define pdTRUE 1\n',
        'task.h': 'typedef void *TaskHandle_t;\n#define taskENTER_CRITICAL() ((void)0)\n'
                  '#define taskEXIT_CRITICAL() ((void)0)\nstatic inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { static int task; return &task; }\n',
        'semphr.h': 'typedef void *SemaphoreHandle_t;\n'
                    'static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { static int mutex; return &mutex; }\n'
                    '#define vSemaphoreDelete(mutex) ((void)(mutex))\n'
                    '#define xSemaphoreTake(mutex, ticks) ((void)(mutex), (void)(ticks), pdTRUE)\n'
                    '#define xSemaphoreGive(mutex) ((void)(mutex))\n',
    }
    for name, body in stubs.items():
        (out / 'freertos' / name).write_text(body)
    (out / 'esp_ota_ops.h').write_text('#include "esp_app_format.h"\n'
                                        'const esp_app_desc_t *esp_ota_get_app_description(void);\n')
    http = Path('user_components/http_app/http_app.c').read_text()
    handler = re.search(r'^static esp_err_t http_get_json\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)
    route = re.search(r'^\s*(DEFF_PAGE_URL\([^\n]*"info\.json"[^\n]*\)),', http, re.M)
    assert handler and route
    (out / 'http_info.inc').write_text(handler[0] + '\nstatic const t_http_page_url route = ' + route[1] + ';\n')
    desc = descriptor((build / 'McLighting.bin').read_bytes())
    (out / 'descriptor.bin').write_bytes(desc)
    revision_header = build / 'json_maker/firmware_git.h'
    revision = re.search(r'"([^"]+)"', revision_header.read_text())[1]
    assert revision == 'unknown' or re.fullmatch(r'[0-9a-f]{7,64}(?:-dirty)?', revision)
    executable = out / 'test_info.exe'
    subprocess.run([os.environ.get('CC', 'clang'), '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    f'-I{out}', f'-I{revision_header.parent}', f'-I{include}', f'-I{esp_common}', '-Itests/led_map',
                    '-Iuser_components/json_maker', '-Iuser_components/settings', '-Imain', 'tests/fw_version/test_info.c',
                    'user_components/json_maker/json_maker.c', '-o', str(executable)], check=True)
    output = subprocess.check_output([str(executable), str(out / 'descriptor.bin')], text=True)
    actual, escaped = map(json.loads, output.splitlines())
    sdk = desc[112:144].split(b'\0')[0].decode()
    assert desc[16:48].split(b'\0')[0].decode() == expected_version
    assert desc[48:80].split(b'\0')[0] == b'McLighting'
    assert actual == dict(firmware='McLightingIDF', version=expected_version, api_version=1,
                          git_revision=revision, sdk_version=sdk)
    assert escaped == dict(actual, version='\x01' * 31, sdk_version='\x01' * 31)
    print(output.splitlines()[0])


if __name__ == '__main__':
    main()
