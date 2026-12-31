# FW-RELEASE-001 — Формирование релиза

Запускайте из корня проекта в подготовленной оболочке ESP8266 RTOS SDK 3.4 с Python 3.8+, Make и Xtensa GCC. Укажите IDF_PATH на локальный SDK с патчем HTTPD, как в [инструкции разработчика](DEVELOPMENT.md). На Windows используйте ту же MSYS32-оболочку и PATH, что и для штатной сборки. TMPDIR, TMP и TEMP должны указывать на доступный для записи каталог.

```sh
python utils/export_release.py --channel prerelease --jobs 8
python utils/export_release.py --channel stable --jobs 8
```

Экспорт запускает штатный Make в новом временном каталоге. При ошибке смотрите .scratch/fw-release-last-build.log. Успешный комплект появляется в releases/v<версия>-<канал>-<коммит>. Каталог с таким именем должен быть свободен. Версия берётся из version.txt. Имена вложений стабильны: McLighting-ESP8266-OTA.bin, McLighting-ESP8266-USB.zip и SHA256SUMS.txt. Пререлиз допускает dirty-сборку с соответствующей отметкой. Для Stable требуется чистое дерево до и после сборки.

## Manifest v1 для Android и USB-программатора

Предложение для согласования с Android-агентом до реализации потребителя. Файл manifest.json находится в корне ZIP, UTF-8. Все адреса и размеры в байтах, JSON integers. Диапазоны полуоткрытые.

| Поле | Смысл |
|---|---|
| format_version | 1 |
| product, chip | McLightingIDF, esp8266 |
| firmware_version | MAJOR.MINOR.PATCH из сборки |
| git_revision, dirty | Полный Git commit и логический признак изменений |
| channel | stable или prerelease |
| flash_size_bytes, sector_size | Требуемая ёмкость Flash и размер сектора |
| flash_mode, flash_frequency | Значения аргументов esptool, например dio и 40m |
| partitions[] | name, type, subtype, offset, size, flags из бинарной таблицы |
| images[] | role, file, offset, size, erase_end, sha256 |

Обязательные роли — bootloader, partition_table и application. Дополнительные роли — ota_data_initial и phy_init, когда они присутствуют в штатном плане SDK. Адреса и параметры берутся из аргументов того же Make-таргета, который строит образы. erase_end — исключающая граница секторного стирания образа. Потребитель должен проверить версию схемы, чип и ёмкость устройства, имена ZIP без путей и дублей, размеры и SHA-256, согласованность таблицы разделов, диапазоны стирания и отсутствие пересечений перед программированием. NVS и пользовательские данные отсутствуют. ZIP предназначен для первоначального программирования, OTA BIN — для обновления приложения.

## Публикация

Для Stable выберите чистый коммит, соберите комплект и проверьте контрольные суммы. Создайте аннотированный тег vMAJOR.MINOR.PATCH на точно том git_revision, который указан в manifest. Для предварительного выпуска используйте vMAJOR.MINOR.PATCH-rc.N и отметку Pre-release на GitHub. На GitLab используйте суффикс тега и явно обозначьте предварительный выпуск в заголовке. Dirty-комплект оставляйте локальным примером. Публикуемый пререлиз собирайте из чистого коммита.

На GitHub приложите три файла к Release. Стабильные ссылки для фактического репозитория:

- [OTA BIN](https://github.com/Exeland/McLightingIDF/releases/latest/download/McLighting-ESP8266-OTA.bin)
- [USB ZIP](https://github.com/Exeland/McLightingIDF/releases/latest/download/McLighting-ESP8266-USB.zip)
- [SHA256SUMS](https://github.com/Exeland/McLightingIDF/releases/latest/download/SHA256SUMS.txt)

При публикации на GitLab задайте стабильные direct_asset_path для каждого файла. Если используются предварительные релизы, указывайте потребителям ссылку на явно выбранный стабильный тег или поддерживайте отдельную стабильную ссылку, поскольку latest может выбирать последний релиз по дате.

### Шаблон Release Notes

```markdown
## McLightingIDF vX.Y.Z — Stable / Pre-release

- Коммит: <полный SHA>
- Цель: ESP8266, Flash <ёмкость из manifest>
- Изменения: <список>
- Проверки: <BUILD, HOST, аппаратные результаты>

OTA: McLighting-ESP8266-OTA.bin
Первоначальная установка: McLighting-ESP8266-USB.zip
Контрольные суммы: SHA256SUMS.txt
```
