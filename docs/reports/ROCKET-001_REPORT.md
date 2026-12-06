# ROCKET-001_REPORT — интеграция Рокет Хоум и унификация настроек MQTT

## 1. Исходный Git HEAD

`df908cba8cc66fba2fc259b3693a33426030f27e` — ветка `fix/ws2812fx-reliability-001`,
рабочее дерево содержало пользовательские правки (MQTT-HW-001, WEB-SETTINGS-001,
LED-MAP-002), сохранённые в полном объёме.

## 2. Итоговый Git HEAD и состояние дерева

HEAD не изменился: `df908cb` (коммиты по задаче не выполнялись). Рабочее дерево
несёт все изменения ROCKET-001 и перенос настроек MQTT в компонент settings.
Статус: `READY FOR REVIEW` до аппаратной проверки.

## 3. Изменённые файлы

### Новые

| Файл | Назначение |
|---|---|
| `user_components/mqtt_control/mqtt_control.c/.h` | Оба диалекта в одном модуле: custom-парсер/формат + Rocket-адаптер (строгий парсер `/set`, форматер снимка, `/get`-матчер, преобразования яркости, таблицы программ и `work_speed`); оба парсера — shell-стиль: таблица `{key, field, scanner}` + `for`; `mqtt_rocket.c/.h` удалены (API включён в `mqtt_control.h`) |
| `user_components/mqtt_control/mqtt_json.h` | Общий JSON-сканер обоих диалектов (ws/take/name/num/rgb/onoff, header-only static inline) |
| `tests/mqtt_control/test_rocket.c` | HOST-тесты адаптера (§15) |
| `docs/ROCKET-HOME_SETUP.md` | Инструкция подключения (§18) |
| `docs/procedures/ROCKET-HW-001.md` | Процедура аппаратных испытаний (§17) |

### Перенос настроек (дополнение владельца)

| Файл | Изменение |
|---|---|
| `user_components/settings/mqtt_settings.c/.h` | Настройки MQTT переехали из `mqtt_control`; `mqtt_settings_t` = член `t_settings` (`mqtt`), работа через `settings_snapshot` / `settings_update_mqtt` / `settings_save`; валидация сохранена |
| `user_components/settings/settings.h` | Типы `t_settings_mqtt`, `t_settings_mqtt_credentials`, enum профилей, член `mqtt` с **единой парой credentials** для обоих профилей (профиль выбирает брокера, не аккаунт), `settings_update_mqtt()` |
| `user_components/settings/settings.c` | (см. выше — таблица дефолтов и валидация) |
| `user_components/app_storage/app_storage.c/.h` | Ключи `s24`–`s31` в таблице NVS-ключей (добавление без смены версии схемы `SETTINGS_DEF_VERS=4`); толерантное чтение отсутствующих mqtt-ключей; `read_field` сообщает присутствие ключа. Дефолты, диапазоны валидации и `default_set` перенесены в settings; вызов миграции делегирован `mqtt_settings_import_legacy()` |
| `user_components/settings/settings.c` | Таблица `SETTINGS_DEFAULTS` (дефолты и диапазоны всех полей — единственный источник), `default_set`, `settings_validate()`; аксессор `settings_update_mqtt` (короткая критическая секция) |
| `user_components/mqtt_control/mqtt_settings.c/.h` | Forwarding-заглушки на новый адрес. **Не удалены**: файлы заблокированы открытым редактором. Удалить при первой возможности — содержимое пустое/перенаправляющее |
| `user_components/mqtt_control/mqtt_settings.c/.h` | Удалены (перенесены в settings) |
| `user_components/mqtt_control/mqtt_service.c`, `user_components/http_app/http_app.c`, `main/McLighting_main.cpp` | Включения нового пути `settings/mqtt_settings.h` |

### ROCKET-001 (адаптер и сервис)

| Файл | Изменение |
|---|---|
| `user_components/mqtt_control/mqtt_service.c` | `/set` для rocket-профиля (снят ранний запрет); `/get` с `{}`/`{ }`/пустой нагрузкой через общий сборочный путь (флаг `get` в сессии); форс-публикация после принятой команды и валидного `/get` даже без изменения состояния; вызовы адаптера вместо `mqtt_control_format(rocket)` |
| `user_components/mqtt_control/mqtt_control.c/.h` | `mqtt_control_format` потерял параметр `rocket` (ветка ушла в адаптер); парсер custom-профиля не изменён |
| `tests/mqtt_control/test_control.c`, `test_service.c`, `test_settings.c`, `test_nvs.cpp`, `run.sh`, `run_nvs.sh` | Обновлены и расширены под адаптер и унифицированное хранилище |
| `tests/led_map/test_led_map.c` | Мок настроек расширен до ключей `s33` и блобов 254 б; счётчики записей 16→26/52 |

## 4. Реализованный MQTT-контракт

- Топики: `generic/<token>[/set|/get|/availability]`, токен `mclighting-<MAC>`;
  state и availability — QoS 0 retained; LWT `offline` retained.
- Команды `/set` (одиночные и комбинированные, атомарно):
  `state ON/OFF`, `brightness 0–100`, `color {r,g,b}`, `program one–ten`,
  `work_speed min|slow|medium|fast|max|turbo`.
- `/get`: пустая нагрузка (оба профиля), `{}`, `{ }` с JSON-пробелами (rocket).
- Публикация полного снимка: после соединения/подписок, `/get`, `/set`
  (в т.ч. повторной), локальных изменений WEB и кнопки, reconnect; порядок
  state → availability.
- Яркость: `%→внутр (p*255+50)/100`, `внутр→% (b*100+127)/255`; все 101
  процентное значение обратимы.
- Скорость: уровни 0/51/102/153/204/255; направление подтверждено по
  `WS2812FX` (`(255 - speed)` в формулах задержек: большее значение —
  быстрее); при публикации выбирается ближайший уровень, фактическая
  скорость не меняется.
- Питание: OFF сохраняет параметры; параметры меняются при OFF без
  включения; отдельное хранение не создавалось.

## 5. Фактические машинные идентификаторы эффектов

Таблица ссылается на перечисления каталога (`FX_MODE_*`), сборка ломается при
переименовании/удалении эффектов:

| Программа | Эффект | Идентификатор | ID |
|---|---|---|---:|
| one | Постоянный свет | `FX_MODE_STATIC` | 0 |
| two | Мигание | `FX_MODE_BLINK` | 1 |
| three | Дыхание | `FX_MODE_BREATH` | 2 |
| four | Заливка | `FX_MODE_COLOR_WIPE` | 3 |
| five | Цикл цветов | `FX_MODE_RAINBOW` | 8 |
| six | Радуга | `FX_MODE_RAINBOW_CYCLE` | 9 |
| seven | Театр | `FX_MODE_THEATER_CHASE` | 13 |
| eight | Мерцание | `FX_MODE_TWINKLE` | 17 |
| nine | Фейерверк | `FX_MODE_FIREWORKS` | 42 |
| ten | Мерцание огня | `FX_MODE_FIRE_FLICKER` | 45 |

Все десять присутствуют, дублей нет. Замечание по отображаемым именам
каталога: машинный `RAINBOW` показывается как «Цикл цветов», `RAINBOW_CYCLE`
как «Радуга» — соответствие выбрано по машинным идентификаторам.

## 6. HOST-тесты и санитайзеры

Компилятор: clang 22.1.8 (Windows), `-fsanitize=address,undefined
-fno-sanitize-recover=all -Werror`; NVS-тест — эмуляция SDK NVS.

- `control.exe` — custom-парсер/формат: PASS.
- `rocket.exe` — адаптер: все 10 программ в обе стороны и уникальность;
  101 процентное и 256 внутренних значений яркости, монотонность и
  обратимость; 6 уровней `work_speed` и ближайший уровень для всех 256
  значений скорости; одиночные/комбинированные/повторные команды; ~30
  вариантов отказа (неизвестные поля, дубликаты, типы, дробные, диапазоны,
  неполный RGB, неизвестные программы, усечённый JSON, NUL, превышение
  384 Б); формат с `program` и без; `/get` `{}`/`{ }`/пустая и 12
  вариантов отказа: PASS.
- `service.exe` — сервис: фрагменты, почта готовности, ранний SUBACK,
  устаревшее поколение, ретрай публикации (state до online), rocket `/get`
  `{}`, `/set` brightness/work_speed, повторная команда, отказ без побочных
  эффектов, `work_speed`→153, mid-session `/get` форсирует публикацию при
  неизменном снимке, эффект вне таблицы публикуется без `program`: PASS.
- `settings.exe` — mqtt-настройки через API settings: дефолты, валидация,
  отказы обновления/сохранения, reset: PASS.
- `nvs.exe` — эмуляция SDK NVS: миграция legacy-`MQTT_CFG` (полная и
  усечённая записи), персистентность унифицированных ключей `s24`–`s33`,
  дефолты при отсутствии записей: PASS.

**SANITIZERS — PASS** (все перечисленные исполняемые файлы под ASan/UBSan).

## 7. Регрессионные проверки

- `tests/led_map` — 17 сценариев хранилища карты + persist: PASS.
- `tests/led_map_http` — HTTP-маршруты, авторизация, транспорт identify,
  Animator mailbox/priority/OTA: PASS.
- `tests/memory_001a_fix` — DNS-границы, HTTPD allocation failures/restart:
  PASS.
- Пользовательский MQTT (custom): парсер и сервисные сценарии — PASS.

**CUSTOM MQTT REGRESSION — PASS.**

## 8. Сравнение BIN, DRAM и IRAM

| Параметр | База (спека) | Итог | Δ |
|---|---:|---:|---:|
| BIN обычный, Б | 686 192 | — | — |
| BIN с UART-диагностикой, Б | 686 656 | 693 936 | +7 280 |
| text, Б | — | 550 297 | — |
| data, Б | — | 143 548 | — |
| bss, Б | — | 17 400 | — |

Рост BIN — rocket-адаптер + валидация + mqtt-блок в settings. bss вырос
примерно на 1,9 КБ (mqtt-блок в `settings_storage` + static-буфер
legacy-записи в app_storage под блокировкой хранилища). Дополнительных
динамических выделений нет: адаптер работает на стеке вызывающей задачи
(буферы ≤384 Б), legacy-чтение — static под `app_storage_lock`.

## 9. Динамические выделения

Отсутствуют. `mqtt_settings.c` и `mqtt_rocket.c` не выделяют память;
`mqtt_service` использует существующие `calloc` сессии.

## 10. WEB-интерфейс

Не изменён: состав настроек, два профиля, JSON-схема, JS-движок,
локализация — результаты WEB-SETTINGS-001 сохранены. Изменения в
`web_interface/*` и `webfiles.h` в этом дереве принадлежат параллельным
задачам (WEB-SETTINGS-001) и ROCKET-001 не затрагиваются.

## 11–12. Диагностический BIN

- Путь: `.scratch/build-esp8266-uart/McLighting.bin`
- Версия прошивки: **0.2.0** (version.txt; была 0.1.0 — добавлена новая
  функциональность: Rocket-профиль, унификация настроек; проверки `0.1.0`
  в образе нет, дескриптор содержит `0.2.0`)
- Размер: 696 944 Б
- SHA-256: `2f006e2ea4c26e00ec21d0eef2790b572376dd9a128c076313a0c408a76f7fc5`
- Примечание: в BIN добавлена диагностическая строка лога IP в `wm_link_up`
  (wifi_manager); контрольная сборка после правки — 0 предупреждений.
  Самостоятельная пересборка даёт собственный SHA-256 (метка времени в
  дескрипторе приложения), источник образа подтверждается HEAD + деревом.
- OTA-раздел 983 040 Б: свободно 289 568 Б (29 %)
- Соответствует HEAD `df908cb` + рабочее дерево (см. §2)

## 13. Команды воспроизводимой сборки

```bash
cmd //d //c "D:\Projects\temp\esp8266\scripts\esp8266.cmd" all \
  "IDF_PATH:=D:/Projects/temp/McLightingIDF/.scratch/memory-001a-fix/sdk" \
  "BUILD_DIR_BASE:=D:/Projects/temp/McLightingIDF/.scratch/build-esp8266-uart"
# HOST-тесты:
IDF_PATH=.scratch/memory-001a-fix/sdk CC=<clang с ASan> \
  MQTT_HOST_OUT=.scratch/rocket-001/host bash tests/mqtt_control/run.sh
IDF_PATH=.scratch/memory-001a-fix/sdk CC=clang CXX=clang++ \
  MQTT_NVS_OUT=.scratch/rocket-001/nvs-host bash tests/mqtt_control/run_nvs.sh
```

Предупреждения компилятора целевой сборки: 0. `git diff --check`: чисто
(после устранения пустой строки в конце `app_storage.c`).

## 14. Процедура ROCKET-HW-001

Подготовлена в `docs/procedures/ROCKET-HW-001.md`: RHW-01–RHW-19, особое внимание прежней
ошибке «Потеря связи», автопубликации снимка после соединения и отмене
ручных публикаций через MQTT Explorer. Аппаратная прошивка не выполнялась.

## 15. Диагностика и WEB-подсказки (дополнено по факту железа и по запросу владельца)

**Наблюдаемость MQTT-команд:** приём команд в UART не логировался вовсе.
Добавлен лог тега `mqtt_ctl` (безусловно, вне `MQTT_RESOURCE_DIAGNOSTICS`):
`broker connected` / `disconnected` / `connection error: refused|transport`
и вердикт по каждой команде — `/set applied: <payload>` / `/get applied` /
`command rejected: <payload>`. HOST-стаб `esp_log.h` для сервиса обновлён
в `tests/mqtt_control/run.sh`.

**Подсказки в WEB-меню MQTT (по явному запросу владельца — отступление от
запрета менять WEB):** полям mqtt-меню в `web_interface/sett_menu.json`
добавлены `description`-ключи по принципу остальных меню
(`mqtt_<id>_description`), тексты внесены в `lang/ru.lang`,
`lang/en.lang`, `lang/default.lang` (ru/en попадают в `webfiles.h`,
перегенерирован конвертером). Тексты отражают фактическую семантику:
rocket фиксированный брокер, custom — свои хост/топик, порт 1883, маски
`+`/`#` в базовом топике, креды из кабинета для rocket. Тест
`node tests/mqtt_control/test_web.js` — PASS.

## 15a. Дефект переполнения стека httpd (найден на железе, исправлен)

**Наблюдаемость MQTT-команд:** приём команд в UART не логировался вовсе.
Добавлен лог тега `mqtt_ctl` (безусловно, вне `MQTT_RESOURCE_DIAGNOSTICS`):
`broker connected` / `disconnected` / `connection error: refused|transport`
и вердикт по каждой команде — `/set applied: <payload>` / `/get applied` /
`command rejected: <payload>`. HOST-стаб `esp_log.h` для сервиса обновлён
в `tests/mqtt_control/run.sh`.

## 15a. Дефект переполнения стека httpd (найден на железе, исправлен)

UART-прогон диагностического BIN обнаружил панику при обращении к настройкам
из WEB: `Stack canary watchpoint triggered` + `LoadStoreAlignment` в цепочке
`read_field → nvs_get_blob → spi_flash_read` в задаче HTTP-сервера
(`HTTPD_DEFAULT_CONFIG`, стек 4096 Б). Причина: для чтения STR-полей NVS
`read_field`/`write_field` держали стековый буфер `SETTINGS_STRING_CAP`,
который вырос с 64 до 254 Б (mqtt.host) — у 4 КБ стека httpd не хватило
запаса; статический буфер к тому же гарантирует выравнивание для
`spi_flash_read`.

Исправление: буфер переноса строковых полей вынесен в static
`settings_blob_scratch[SETTINGS_STRING_CAP]` (все входы уже держат
`app_storage_lock`), аналогично статизирован `imported` (~920 Б) в
`app_storage_read_settings`. Стеки задач не менялись (§14).

## 16. Известные ограничения и неподтверждённая функциональность

- Эффект вне таблицы программ публикуется без поля `program`; поведение
  панели (сохранит ли прежнюю программу) — проверить в RHW-12.
- Скорость в редакторе Рокет Хоум ограничена шестью уровнями `work_speed`;
  точная скорость передаётся только локально.
- Незашифрованный MQTT 1883 — экспериментальный режим (TLS не реализован
  по ограничению задачи).
- Free-тариф платформы без признака «Приоритетное устройство» не принимает
  публикации в топик состояния — раньше это маскировалось под дефект
  прошивки; в панели обязательно выставить признак.
- Управление через Алису не проверялось (RHW-17/18, NOT TESTED).
- Runtime heap/Stack HWM не измерялись (RHW-19, NOT TESTED).
- `broker.json` в рабочем дереве содержит `mqtt://mq.rocket-home.ru` —
  префикс схемы ломает `check_broker.py` (paho резолвит его как имя хоста).

## Итоговые статусы

```text
ROCKET-001 — READY FOR REVIEW

HOST — PASS
SANITIZERS — PASS
CUSTOM MQTT REGRESSION — PASS
TARGET BUILD — PASS
ROCKET HARDWARE — NOT TESTED
ALICE — NOT TESTED
RUNTIME MEMORY — NOT TESTED
```
