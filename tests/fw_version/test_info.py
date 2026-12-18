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
    out = Path(os.environ.get('FW_VERSION_HOST_OUT', '.scratch/fw-version-001/host')).resolve()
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
    discovery = re.search(r'^static esp_err_t http_get_discovery\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)
    dispatch = re.search(r'^static esp_err_t http_server_get_handler\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)
    assert handler and route and discovery and dispatch
    session_functions = [re.search(r'^static (?:uint32_t|void|bool) http_session_' + name +
                                   r'\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)[0]
                         for name in ('owner', 'clear', 'reset_timer', 'refresh', 'touch')]
    post = re.search(r'^static esp_err_t http_server_post_handler\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)[0]
    deadline = re.search(r'^#define HTTP_SESSION_MS \d+U$', http, re.M)[0]
    (out / 'http_session.inc').write_text('\n'.join([deadline] + session_functions + [post]) + '\n')
    controls = [re.search(r'^(?:static )?(?:bool|esp_err_t) ' + name +
                          r'\([^\n]+\)\n\{.*?^\}', http, re.M | re.S)[0]
                for name in ('http_led_map_authorized', 'http_control_post', 'http_control_get')]
    (out / 'http_control.inc').write_text('\n'.join(controls) + '\n')
    assert re.search(r'route.uri = "/discovery\.json";\s+route.handler = http_get_discovery;', http)
    assert re.search(r'X\(HTTP_RESPONSE_DISCOVERY, 0x0b, NULL, "200 OK", "application/json",\s*\\\s*'
                     r'"Cache-Control", "no-store", NULL, NULL\)', http)
    (out / 'http_info.inc').write_text(handler[0] + '\n' + discovery[0] + '\n' + dispatch[0] +
                                      '\nstatic const t_http_page_url route = ' + route[1] + ';\n')
    mqtt = Path('user_components/mqtt_control/mqtt_service.c').read_text()
    device_id = re.search(r'^bool mqtt_service_device_id\([^\n]+\)\n\{.*?^\}', mqtt, re.M | re.S)
    assert device_id
    (out / 'device_id.inc').write_text(device_id[0] + '\n')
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
                    'user_components/json_maker/json_maker.c',
                    'user_components/mqtt_control/mqtt_control.c', '-o', str(executable)], check=True)
    output = subprocess.check_output([str(executable), str(out / 'descriptor.bin')], encoding='utf-8')
    actual, found, repeated, renamed, escaped = map(json.loads, output.splitlines())
    sdk = desc[112:144].split(b'\0')[0].decode()
    assert desc[16:48].split(b'\0')[0].decode() == expected_version
    assert desc[48:80].split(b'\0')[0] == b'McLighting'
    assert actual == dict(firmware='McLightingIDF', version=expected_version, api_version=1,
                          git_revision=revision, sdk_version=sdk)
    assert escaped == dict(actual, version='\x01' * 31, sdk_version='\x01' * 31)
    assert found == repeated == dict(type='McLighting', name='esp_"\\\x01é',
                                     id='mclighting-aabbccddeeff', firmware='McLightingIDF',
                                     version=expected_version, api_version=1)
    assert type(found['api_version']) is int
    assert renamed == dict(found, name='esp_1964')
    print(output.splitlines()[3])


if __name__ == '__main__':
    main()
