# McLightingIDF

Контроллер WS2812 на ESP8266 с WEB-интерфейсом. Основная сборка использует ESP8266 RTOS SDK v3.4, Xtensa GCC 8.4 и Make. Штатный драйвер ленты — UART1 на GPIO2.

## Сборка прошивки

В Windows запустите в VS Code задачу **ESP8266: Build**. Она ожидает SDK и инструменты в соседней папке `esp8266` и записывает образ в `build-esp8266/McLighting.bin`. Задачи Build, Clean, Menuconfig, Flash и Monitor используют общий каталог.

Из корня проекта ту же сборку можно запустить в `cmd.exe`.

```bat
..\esp8266\scripts\esp8266.cmd all "BUILD_DIR_BASE=$(CURDIR)/build-esp8266"
```

Для обычной сборки достаточно уже включённого в проект `user_components/http_app/webfiles.h`. Если изменились файлы в `web_interface/`, обновите встроенные ресурсы через `compress_web_files.bat`. Конвертеру нужен Python 3 и локально установленные зависимости.

```bat
python -m pip install --target utils/web_converter/.deps -r utils/web_converter/requirements.txt
compress_web_files.bat
```

Точка доступа по умолчанию открывает WEB-интерфейс по адресу `http://10.10.0.1`. При использовании прокси добавьте этот адрес в исключения для прямого подключения.

- [Заметки по развитию платформы](PLATFORM_NOTES.md)
- [Результаты WS2812FX и измерения памяти](WS2812FX-RELIABILITY-001_REPORT.md)
