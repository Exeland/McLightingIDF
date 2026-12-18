# McLightingIDF

Контроллер WS2812 на ESP8266 с WEB-интерфейсом. Основная сборка использует ESP8266 RTOS SDK v3.4, Xtensa GCC 8.4 и Make. Штатный драйвер ленты — UART1 на GPIO2.

Управление подсветкой доступно через WEB и MQTT. LED Map связывает физические индексы с координатами для ручного картирования и пространственных эффектов.

- main/ запускает приложение и Animator.
- user_components/ содержит драйвер WS2812, эффекты, HTTP, MQTT и хранилище.
- web_interface/ содержит исходники WEB, utils/ — инструменты сборки, 	ests/ — проверки.

Подготовьте SDK и соберите проект по [инструкции разработчика](docs/DEVELOPMENT.md). В Windows после подготовки SDK доступна задача VS Code **ESP8266: Build**. Образ приложения появляется в uild/McLighting.bin. В режиме точки доступа WEB по умолчанию открывается на http://10.10.0.1.

- [Архитектура](docs/ARCHITECTURE.md)
- [Инженерные выводы](docs/ENGINEERING_NOTES.md)
- [Дорожная карта](docs/ROADMAP.md)
- [Настройка Rocket Home](docs/ROCKET-HOME_SETUP.md)