# Разработка и проверки

Основная сборка работает с ESP8266 RTOS SDK v3.4, Xtensa GCC 8.4 и GNU Make. Для Windows используется соседний комплект `../esp8266` с MSYS32, Python и toolchain в `tools/xtensa-lx106-elf/bin`. Версии и подпроекты SDK зафиксируйте до применения патча. Использованная ревизия SDK — `89a3f254b63819035f65d9c5dcdae8864f1a6a8a`.

## Подготовка SDK

Из корня проекта в Bash создайте изолированный checkout. Инициализация нового checkout требует доступа к репозиториям SDK и его подпроектов.

```sh
sdk="$PWD/.local/esp8266-sdk-v3.4"
git clone https://github.com/espressif/ESP8266_RTOS_SDK.git "$sdk"
git -C "$sdk" checkout 89a3f254b63819035f65d9c5dcdae8864f1a6a8a
git -C "$sdk" submodule update --init --recursive
for patch in "$PWD"/sdk_patches/esp8266-v3.4-httpd-{uri-oom,lifecycle}.patch; do
    git -C "$sdk" apply --check "$patch"
    git -C "$sdk" apply "$patch"
    git -C "$sdk" apply --reverse --check "$patch"
done
```

Если патч URI уже установлен, примените только lifecycle. Подготовленная копия нужна всем задачам ESP8266 в VS Code. Make проверяет оба патча и версию MAJOR.MINOR.PATCH из `version.txt`. /info.json отдаёт версию из OTA-дескриптора, ревизию Git с признаком dirty и версию SDK. В экспорте без Git ревизия отображается как unknown. Параметры платы и разметка берутся из `sdkconfig`, `sdkconfig.defaults` и `partitions.csv`.

## Сборка

Из PowerShell в корне проекта выполните команды ниже. У каждой сборки отдельный каталог артефактов и собственный временный каталог.

```powershell
& ../esp8266/tools/msys32/usr/bin/bash.exe --noprofile --norc utils/build-esp8266.sh normal
& ../esp8266/tools/msys32/usr/bin/bash.exe --noprofile --norc utils/build-esp8266.sh diag
```

Результаты находятся в `build/` и `build-diagnostics/`. Для сравнения после перемещения SDK сверяйте абсолютные строки исходников, сгенерированный sdkconfig.h, OTA-дескриптор и вклады отдельных объектов в MAP. Короткий путь SDK уменьшает строки диагностики в Flash, а новое размещение влияет на литеральные пулы, код и выравнивание при линковке. В контрольной паре SDK и конфигурация совпали, размер BIN уменьшился на 304 Б при тех же размерах IRAM и DRAM. Диагностический вариант включает статистику кадров, первый сбой UART, отметки памяти и GCC `.su` для анализа стека. Сравнивайте размер `McLighting.bin` и секции `McLighting.elf` через `xtensa-lx106-elf-size -A`, сверяя размещение с `McLighting.map`. Значения heap и HWM берите из диагностического журнала. Процессорное время и wall-time следует рассматривать отдельно, а boot minimum учитывает всю эпоху загрузки.

## WEB и HOST

```sh
python -B utils/web_converter/webConverter.py
python -B utils/web_converter/webConverter.py --check
```

Конвертер создаёт `web_assets.bin`, `web_assets.h` и промежуточные gzip-файлы в `user_components/http_app/data/web/`. Параметр --all-assets дополнительно сжимает файлы вне встроенного набора. Примеры JSON и default.lang обслуживаются рабочими HTTP-обработчиками. Make встраивает BIN, а HTTP использует смещения из заголовка. Обновляйте пару вместе. Для обычной упаковки достаточно Python 3, дополнительные зависимости относятся к опциональной минификации.

Исходники LED Map разделены между `web_interface/js/ledmap.js` и файлами `ledmap_*.js`. Конвертер объединяет их в порядке зависимостей в один ресурс `js/ledmap.js`, который загружает страница редактора.

В Bash с C/C++ компиляторами запустите `tests/{led_map,led_map_http,led_map_spatial,mqtt_control,ws2812_uart}/run.sh` по одному и `tests/mqtt_control/run_nvs.sh`. Для `tests/memory_001a_fix/run.sh` укажите `IDF_PATH` на пропатченный SDK и используйте Clang с ASan/UBSan. Переменная `PYTHON` выбирает интерпретатор для извлечения исходника HTTPD. Проверка дескриптора версии запускается как `python tests/fw_version/test_info.py build` с заданным `IDF_PATH` и toolchain в PATH.

Для JS используйте Node и файлы `test_*.js` в `tests/{led_map_web,mqtt_control,fw_version}`. Для браузерного стенда запустите Chrome с отдельным профилем, headless и CDP на loopback-порту 9338, затем `python tests/led_map_web/browser.py` с пакетом `websocket-client`. Снимки направляйте в `LED_MAP_ARTIFACTS`. Для проверки камеры на имитаторе выполните `python tests/camera_feasibility/run.py` с пакетами `websocket-client` и Pillow. Запускайте стенд с отдельным рабочим каталогом, если нужно сохранить прежние результаты. Сетевую проверку MQTT настраивайте по `tests/mqtt_control/broker.example.json`, локальные учётные данные оставляйте в игнорируемом `broker.json`.

Для отдельной сессии диагностики `python utils/capture_uart.py COM10 .scratch/uart.log --seconds 60` записывает UART с отметками времени. Требуется pyserial. Проверьте журнал перед передачей.

Проверка `tests/fw_version/test_info.py` также прогоняет production-обработчик discovery с версией из собранного BIN и тестовыми настройками и MAC. Для параллельного запуска или нового каталога артефактов задайте `FW_VERSION_HOST_OUT`.

## Подготовка OTA

Для передачи подготовьте образ приложения `McLighting.bin`, его SHA-256, версию и карту секций. Сверьте размер образа с фактическим размером целевого OTA-раздела по `partitions.csv`. Перед отдельной сессией на устройстве зафиксируйте текущий слот, сохраните настройки и карту и подготовьте проверенный образ возврата. Проверка имени проекта для штатного образа может завершиться после записи, прежде чем слот будет активирован. Отклонённый образ способен заменить содержимое неактивного слота. Имя проекта проверяет совместимость формата, происхождение образа нужно контролировать отдельно.

## Хранение материалов

Постоянные инструменты храните в `utils/` или `tests/`. Используйте `build/`, `build-diagnostics/` и `.scratch/` для временных результатов. Переносите выводы завершённых этапов в актуальные документы и сохраняйте критические исходные измерения. Обновляйте существующий документ и сохраняйте регрессионные тесты.
