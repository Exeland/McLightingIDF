# MQTT-INTEGRATION-001A

## Вывод

MQTT-INTEGRATION-001 увеличил UART BIN на **157 696 Б**. Custom и Rocket передают `MQTT_TRANSPORT_OVER_TCP`, однако SDK по умолчанию регистрирует также SSL, WS и WSS. Эти ссылки удерживают TLS, поддержку WebSocket и транзитивные зависимости в ELF. Изолированная сборка с отключёнными транспортами MQTT экономит **117 344 Б** (74,4% исходного прироста). Остаётся **40 352 Б** прироста относительно `4444b2e`.

| UART-сборка | BIN, Б | DRAM, Б | IRAM, Б | Свободно в OTA, Б |
|---|---:|---:|---:|---:|
| База `4444b2e` | 645 840 | 13 752 | 27 039 | 337 200 |
| MQTT-INTEGRATION-001 | 803 536 | 14 136 | 27 343 | 179 504 |
| MQTT TCP-only | 686 192 | 13 820 | 27 343 | 296 848 |
| MQTT TCP-only с UART-диагностикой | 686 656 | 13 820 | 27 343 | 296 384 |

DRAM — `.dram0.data` + `.dram0.bss`. IRAM — `.iram0.vectors` + `.iram0.text` + `.iram0.bss`. Размеры приведены без межсекционных зазоров. Все образы вмещаются в OTA-раздел `0xF0000`.

**Для аппаратных испытаний** — [TCP-only с UART-диагностикой](.scratch/mqtt-integration-001/build-tcp-diagnostics/McLighting.bin), SHA-256 `CB3B0321E095C43177D6F038354240D5916709D54D8C97FFB6D4155FEE151BA9`. Диагностика добавила 464 Б к BIN без изменения статических DRAM и IRAM. ELF подтверждает наличие `uxTaskGetStackHighWaterMark`, `esp_get_free_heap_size` и `esp_get_minimum_free_heap_size`.

## Вклад в Flash

По MAP, `.flash.text` выросла на 128 872 Б, `.flash.rodata` на 28 744 Б. Вместе это **157 616 Б**, ещё 80 Б разницы приходится на остальную структуру BIN. Для библиотек использованы размеры входных секций MAP после relaxation. WEB выделен из `libhttp_app.a` по размерам массивов ELF. Строки таблицы взаимно исключаются.

| Компонент | Прирост базы → MQTT, Б | Flash в TCP-only, Б |
|---|---:|---:|
| mbedTLS | 102 522 | 51 076 |
| esp-mqtt, `libmqtt.a` | 14 609 | 13 466 |
| TLS transport, `transport_ssl.o` | 1 950 | 0 |
| ESP-TLS, `libesp-tls.a` | 5 380 | 0 |
| WebSocket transport, `transport_ws.o` | 3 647 | 61 |
| TCP transport, `transport_tcp.o` | 1 415 | 1 415 |
| Общий слой `libtcp_transport.a` | 1 071 | 1 021 |
| MQTT приложения, service и settings | 5 112 | 5 112 |
| MQTT JSON, парсер и сериализатор `mqtt_control.o` | 3 618 | 3 618 |
| HTTP-приложение без WEB-массивов | 2 607 | 13 143 |
| WEB, gzip-массивы | 2 105 | 28 975 |
| HTTPD SDK | 690 | 11 067 |
| lwIP | 5 026 | 90 350 |
| libc nano | 3 578 | 16 179 |
| main | 852 | 10 143 |
| Остальные атрибутированные разницы | 2 223 | — |
| Выравнивание и неатрибутированный остаток MAP | 1 211 | — |
| **Всего по выходным секциям Flash** | **157 616** | **660 486** |

| Крупнейшие объекты | Прирост, Б | Крупнейшие символы ELF | Прирост, Б |
|---|---:|---|---:|
| `ssl_tls.o` | 15 022 | `esp_sha1_transform` | 4 382 |
| `mqtt_client.o` | 10 872 | `mbedtls_internal_md5_process` | 2 256 |
| `ssl_srv.o` | 7 735 | `ciphersuite_definitions` | 1 960 |
| `x509_crt.o` | 7 393 | `ssl_decrypt_buf` | 1 586 |
| `rsa.o` | 7 273 | `ssl_parse_client_hello` | 1 483 |
| `ssl_cli.o` | 7 036 | `esp_mqtt_set_config` | 1 354 |
| `oid.o` | 5 141 | `ssl_parse_server_hello` | 1 137 |
| `sha1.o` | 4 961 | `mbedtls_ssl_derive_keys` | 1 104 |
| `ssl_ciphersuites.o` | 4 820 | `esp_mqtt_task` | 928 |
| `http_app.o`, включая WEB | 4 732 | `mqtt_control_parse` | 762 |

В TCP-only ELF остались `esp_transport_tcp_init` и 61 Б `esp_transport_ws_set_path`, на которые ссылается общий разбор URI в SDK. `esp_transport_ws_init`, `ws_connect`, `esp_transport_ssl_init` и `esp_tls_conn_new_*` исключены. mbedTLS вернулся к 51 076 Б базовой прошивки. Для остатка WS не требуется патч SDK.

## Сравнительная сборка

Использован тот же изолированный SDK `89a3f254b63819035f65d9c5dcdae8864f1a6a8a` с HTTPD-патчем и копия исходного `sdkconfig`. В ней выключены `CONFIG_MQTT_TRANSPORT_SSL` и `CONFIG_MQTT_TRANSPORT_WEBSOCKET`. Зависимый `CONFIG_MQTT_TRANSPORT_WEBSOCKET_SECURE` исчез после генерации Kconfig. Других различий в конфигурациях нет. Вариант получен через `make all` с отдельными `SDKCONFIG` и `BUILD_DIR_BASE`. Для будущей поддержки TLS достаточно снова включить соответствующий транспорт в профиле сборки.

Обе TCP-only сборки скомпилированы и слинкованы без предупреждений компилятора. [MAP базы](.scratch/mqtt-integration-001/baseline-build/McLighting.map) · [MAP MQTT-001](.scratch/mqtt-integration-001/build/McLighting.map) · [MAP TCP-only](.scratch/mqtt-integration-001/build-tcp/McLighting.map) · [Конфигурация TCP-only](.scratch/mqtt-integration-001/sdkconfig-tcp)

TCP-only без диагностики — [McLighting.bin](.scratch/mqtt-integration-001/build-tcp/McLighting.bin), SHA-256 `F2487C7EBB772E26B7B88FF51DF3E5F25D7A5C13143B6C6BEFFD3D18A4B86488`.

## Замеры на устройстве

Флаг сборки `EXTRA_CFLAGS="-fstack-usage -DMQTT_RESOURCE_DIAGNOSTICS"` включает UART-строки с тегом `mqtt_resources`. API ESP8266 дают текущий free heap и минимум за время работы. Управляющая задача замеряет свой HWM сама. HWM задачи SDK считывается из контекста `mqtt_task` на событиях CONNECTED, DATA и SUBSCRIBED и выводится управляющей задачей с интервалом 10 с. В этом порте элемент стека имеет размер 1 Б. До первого замера SDK поле равно нулю. Строки `init` и `stopped` содержат только замеры heap, в полях HWM у них нули. Замеры HWM выводятся в `running`. Для сравнения зафиксировать `init`, работу с отключённым MQTT, `running` после обмена командами, `running` после reconnect и `stopped`. Стеки и буферы прежних размеров. Фактические значения пока **NOT TESTED**.

## Mosquitto для аппаратного этапа

В окружении отсутствуют Mosquitto и контейнерный рантайм. Загрузка официального Windows-пакета из песочницы завершилась ошибкой подключения к порту 443. Ниже сценарий для установленного Mosquitto. [Загрузка Eclipse Mosquitto](https://mosquitto.org/download/)

1. На тестовой машине создать файл паролей командой `mosquitto_passwd -c mqtt-test.pw mclighting-test`. Создать `mosquitto-test.conf`, подставив вместо `192.168.1.10` адрес тестовой машины и указав абсолютный путь к файлу паролей. Запустить `mosquitto -c mosquitto-test.conf -v`.

   ```conf
   listener 18883 192.168.1.10
   allow_anonymous false
   password_file D:/mqtt-test/mqtt-test.pw
   persistence false
   ```

2. Задать в WEB Custom тот же адрес, порт и тестовую учётную запись, базовый топик `mclighting/test`. На тестовой машине открыть подписку. Проверить начальный снимок и `online`. Второй экземпляр подписчика должен получить оба как retained.

   ```powershell
   $mqttArgs = @('-h','192.168.1.10','-p','18883','-V','mqttv311','-u','mclighting-test','-P',$env:MQTT_TEST_PASSWORD)
   mosquitto_sub @mqttArgs -q 0 -t 'mclighting/test/#' -F '%r %t %p'
   ```

3. В другом терминале задать тот же массив аргументов. До отправки команд убедиться, что новая подписка не получает retained `/set` или `/get`. Опубликовать команды без retain. Проверить, что `/get` возвращает полный снимок, а яркость меняется без включения физического выхода.

   ```powershell
   '{"state":"OFF","brightness":128}' | mosquitto_pub @mqttArgs -q 0 -t 'mclighting/test/set' -s
   mosquitto_pub @mqttArgs -q 0 -t 'mclighting/test/get' -n
   ```

4. Выключить MQTT в WEB и проверить retained `offline`. Включить MQTT, оборвать Wi‑Fi или питание устройства и дождаться LWT `offline`. После восстановления проверить `online`, самый свежий снимок, команды и UART-замеры. Сохранить журнал брокера и UART без тестовых секретов.

## Git

HEAD `4444b2e6b1bc6dd8ff816ec470342c9ab45167fc`, ветка `fix/ws2812fx-reliability-001`, на 10 коммитов впереди `origin/fix/ws2812fx-reliability-001`. Рабочее дерево содержит незакоммиченные правки. MQTT-INTEGRATION-001 добавляет компонент и тесты MQTT, изменения Animator и Settings, NVS и сброс, координацию Wi-Fi/OTA, HTTP API, WEB и локализацию, сгенерированные WEB-ресурсы и инструкции. Отдельно присутствуют прежние отчёты и аппаратные сценарии LED Map, правки WEB-конвертера и каталога задач VS Code. Существующие правки сохранены. В 001A добавлены этот отчёт и условная диагностика в `mqtt_service.c`. Корневой `sdkconfig`, общий SDK, WS2812FX, LED Map, UART-драйвер и таблица разделов не изменены. Уже выполненные HOST-тесты не повторялись. Прошивка, push и merge не выполнялись.
