# McLightingIDF

Контроллер WS2812 на ESP8266 с WEB-интерфейсом. Основная сборка использует ESP8266 RTOS SDK v3.4, Xtensa GCC 8.4 и Make. Штатный драйвер ленты — UART1 на GPIO2.

## Сборка прошивки

В Windows запустите в VS Code задачу **ESP8266: Build**. Задачи ESP8266 используют инструменты из соседней папки `esp8266` и изолированную копию SDK в `.scratch/memory-001a-fix/sdk`. Подготовьте эту копию по [инструкции применения патча HTTPD](docs/reports/MEMORY-001A-FIX_REPORT.md#применение-патча-и-воспроизведение). Общий каталог задач для артефактов сборки — `.scratch/build-esp8266-patched`, образ — `McLighting.bin`.

Задачи VS Code передают Git исключение `safe.directory` только для этой копии SDK и только для процессов задачи. Это позволяет использовать копию, созданную под учётной записью песочницы. Из корня проекта ту же сборку можно запустить в `cmd.exe`, если копия SDK принадлежит текущему пользователю.

```bat
..\esp8266\scripts\esp8266.cmd all "IDF_PATH:=$(realpath %CD:\=/%)/.scratch/memory-001a-fix/sdk" "BUILD_DIR_BASE:=$(realpath %CD:\=/%)/.scratch/build-esp8266-patched"
```

Для обычной сборки достаточно уже включённого в проект `user_components/http_app/webfiles.h`. Если изменились файлы в `web_interface/`, обновите встроенные ресурсы через `compress_web_files.bat`. Конвертеру нужен Python 3 и локально установленные зависимости.

```bat
python -m pip install --target utils/web_converter/.deps -r utils/web_converter/requirements.txt
compress_web_files.bat
```

Точка доступа по умолчанию открывает WEB-интерфейс по адресу `http://10.10.0.1`. При использовании прокси добавьте этот адрес в исключения для прямого подключения.

- [Заметки по развитию платформы](docs/PLATFORM_NOTES.md)
- [Результаты WS2812FX и измерения памяти](docs/reports/WS2812FX-RELIABILITY-001_REPORT.md)
