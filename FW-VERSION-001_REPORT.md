# FW-VERSION-001

**FW-VERSION-001 — READY FOR REVIEW**

**HARDWARE — NOT TESTED**

## Версия и контракт

Единственный источник версии прошивки — `version.txt`. Для выпуска измените его строку в формате `MAJOR.MINOR.PATCH` и запустите обычную сборку. Начальная версия `0.1.0` заменяет прежнее целочисленное поле `2` из `sdkconfig`. Make передаёт версию штатному механизму `PROJECT_VER` SDK. Проверка сборки отклоняет несовместимые флаги `sdkconfig`, которые переопределяют или убирают поле версии. Код читает её через `esp_ota_get_app_description()`. Имя проекта в OTA-дескрипторе остаётся `McLighting`, чтобы сохранить проверку совместимости обновлений.

В сборке компонента `json_maker` короткая ревизия выводится из Git. Изменённые и неотслеживаемые файлы, видимые в `git status`, дают суффикс `-dirty`. Экспорт исходников без `.git` получает `unknown`. Генерируемый заголовок меняется только при смене значения. Это не требует сети и не влияет на версию выпуска.

Отдельного информационного endpoint в исходной базе не было. `GET /info.json` использует общую авторизацию GET и JSON-ответ `200 OK`, `Content-Type: application/json`, с отключённым кешированием. Без действующей сессии запрос с локальным Host получает штатный `404`. Настройки и состояние по прежним URL сохранены. `api_version` ведётся отдельно в `json_maker.c`. `sdk_version` содержит точную строку SDK из OTA-дескриптора. В проверенном SDK суффикс `-dirty` отражает обязательный локальный патч HTTPD.

HOST-проверка получила следующее тело ответа от HTTP JSON-обработчика с дескриптором из целевого BIN.

```json
{"firmware":"McLightingIDF","version":"0.1.0","api_version":1,"git_revision":"5bc351e-dirty","sdk_version":"v3.4-dirty"}
```

Обработчик использует существующий JSON-буфер размером 640 Б и его мьютекс. Ошибка форматирования или захвата буфера приводит к `503`. Генерация ответа не делает новых динамических выделений. При запуске сервера ещё один URI добавляет слот, объект маршрута и копию строки URI.

## Проверки

| Сценарий | Результат |
| --- | --- |
| Полная ESP8266 UART-сборка | PASS. Xtensa GCC 8.4.0, SDK v3.4 `89a3f254b63819035f65d9c5dcdae8864f1a6a8a` с обязательным патчем. MEM-02 и UART подтверждены по MAP. |
| Обязательный SDK-патч | PASS. Исходный SDK без патча остановил `all` до компиляции приложения. `McLighting.elf` не создан. |
| Метаданные OTA | PASS. Дескриптор найден в начале второго сегмента BIN по смещению `0x78c50`. В нём версия `0.1.0`, имя `McLighting` и SDK `v3.4-dirty`. В ELF `esp_app_desc` находится по адресу `0x40288c50`, `get_info_json_data` по `0x40248c9c`. |
| Экспорт без `.git` | PASS. Полная сборка. JSON вернул `git_revision: "unknown"`. |
| Инкрементальная смена версии | PASS. В экспорте изменён только `version.txt` с `0.1.0` на `0.1.1`. Повторный `make all` обновил `esp_app_desc.o`, BIN и возвращаемую версию. Проверка отклонила многострочный `version.txt`. Основная рабочая копия осталась на `0.1.0`. |
| JSON на HOST, ASan/UBSan | PASS. Исполнены фактические getter и HTTP JSON-обработчик с данными из OTA-образа. JSON разобран парсером. Проверены максимальное экранирование обоих полей дескриптора, отсутствующий NUL и ошибка захвата буфера. |
| WEB | PASS. JS существующей вкладки и общий загрузчик проверены под Node с DOM/XHR-заглушками. Русские и английские подписи, заполнение пяти полей, HTTP `503` и некорректный JSON-объект. Штатный конвертер обновил встроенные HTML, CSS и словари. `--check` показал 0 устаревших выходных файлов. |
| Регрессия | PASS. Существующие LED Map HTTP и Animator HOST-тесты. `git diff --check` прошёл. |

Команды выполняются из корня проекта в подготовленных средах ESP8266 и HOST. `IDF_PATH` указывает на изолированный SDK с патчем. Для HOST требуется Clang с ASan/UBSan.

```bash
out="$PWD/.scratch/fw-version-001/build-final"
make -j8 IDF_PATH="$IDF_PATH" BUILD_DIR_BASE="$out" WS2812_BACKEND=uart all
python -B tests/fw_version/test_info.py "$out"
node tests/fw_version/test_about.js
bash tests/led_map_http/run.sh
python -B utils/web_converter/webConverter.py --repopath . --check
git diff --check
```

## Размеры образа

Сравнение с UART-базой MEMORY-001A-FIX-CLOSE. IRAM включает векторы, код и BSS.

| Параметр | До, Б | После, Б | Δ, Б |
| --- | ---: | ---: | ---: |
| BIN | 645 024 | 645 856 | +832 |
| DRAM data | 2 632 | 2 632 | 0 |
| DRAM bss | 11 120 | 11 120 | 0 |
| IRAM | 27 039 | 27 039 | 0 |

Целевые файлы и журналы находятся в `.scratch/fw-version-001/`. При сравнении использованы `McLighting.bin` и секции из `xtensa-lx106-elf-size -A McLighting.elf`. Потребление heap на устройстве не измерялось.

## Файлы и Git

- `version.txt`, `Makefile`, `sdkconfig` — источник версии и проверка конфигурации сборки.
- `user_components/json_maker/component.mk`, `json_maker.c`, `json_maker.h` — Git-ревизия и информационный JSON.
- `user_components/http_app/http_app.c`, `webfiles.h` — маршрут и встроенные WEB-ресурсы.
- `web_interface/about.html`, `style.css`, `lang/default.lang`, `lang/en.lang`, `lang/ru.lang` — информационная вкладка и локализация.
- `tests/fw_version/test_info.c`, `test_info.py`, `test_about.js` — HOST-проверки информационного HTTP-ответа и вкладки.
- `FW-VERSION-001_REPORT.md` — результаты.

Проверенные артефакты собраны из рабочей копии на базе `5bc351e692a8f06f073aa25775176f351df41d62`. После приёмки FW-VERSION-001 зафиксирован отдельным локальным коммитом `feat: add firmware version and information API`, содержащим этот отчёт. В рабочем `version.txt` осталась версия `0.1.0`. Пользовательская правка `utils/web_converter/webConverter.py` и остальные исходные пользовательские файлы сохранены вне коммита. Проверялся штатный Make-путь проекта с обязательным патчем HTTPD из MEMORY-001A-FIX-CLOSE. Аппаратные операции, push и merge не выполнялись. LED-MAP-004A не начат.
