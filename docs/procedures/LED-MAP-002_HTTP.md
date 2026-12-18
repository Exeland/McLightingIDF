# HTTP API карты и идентификации LED

Новые маршруты используют существующую сессию устройства по IP клиента. Войдите через `POST /run?cmd=pswd%20...` и отправляйте запросы с того же адреса. Сессия продлевается при авторизованном запросе и истекает после 5 минут бездействия.

```bash
base='http://10.10.0.1'
read -rs -p 'Device password: ' password
curl --fail --get -X POST --data-urlencode "cmd=pswd $password" "$base/run"
unset password

curl --fail "$base/ledmap.json"
curl --fail "$base/ledmap.bin" --output map.bin
curl --fail -X POST -H 'Content-Type: application/octet-stream' \
  --data-binary @map.bin "$base/ledmap.bin"
curl --fail -X DELETE "$base/ledmap.bin"
```

`GET /ledmap.json` возвращает `version`, `stored`, `loaded`, `compatible`, `ready`, `complete`, `device_count`, `count`, `width`, `height` и `assigned`. `stored` может быть `absent`, `present` или `unknown`. `ready` требует совместимого количества LED и хотя бы одного назначения. `complete` описывает полноту карты независимо от совместимости. При отсутствии активной карты её числовые поля равны нулю.

Формат `ledmap.bin` — v1. Четыре поля `uint16_t` в Little Endian задают версию, количество, ширину и высоту. Далее идут пары байтов X/Y в порядке физических индексов и битовая маска назначений. Индексы начинаются с 0. Для 384 LED диапазон длины составляет 11–824 байта. Можно загрузить пустую по назначениям, частичную или несовместимую карту. Если соединение оборвалось после отправки файла, сверьтесь с `GET /ledmap.json` и `GET /ledmap.bin`.

```bash
curl -i -X POST "$base/ledidentify/start"
curl -i -X POST "$base/ledidentify/select?index=0&brightness=64"
curl -i "$base/ledidentify.json"
curl -i -X POST "$base/ledidentify/blackout"
curl -i -X POST "$base/ledidentify/stop"
```

Для SELECT обязательны физический индекс и десятичная яркость 1–255. Необязательный параметр `color` задаёт ненулевой RGB шестью шестнадцатеричными цифрами. Если его нет, используется белый. Остальные команды принимают пустой POST без query-параметров. GET возвращает `state` (`normal`, `blackout`, `selected`), `device_count`, `index`, `brightness`, `color`, `timeout_ms`, `remaining_ms`, `pending`, `pending_id`, `last_id`, `last_result` и `output_valid`. Режим завершается после 30 секунд без успешного START, SELECT или BLACKOUT. Штатные команды управления и OTA также завершают сеанс идентификации. Все новые GET используют `Cache-Control: no-store`.

Ответ на принятую команду содержит `command_id` и `result`. При 504 сохраните `command_id` и опрашивайте `GET /ledidentify.json`. Пока `pending` равен true, конкурирующая команда получает 503. После завершения проверяйте `last_id` и `last_result`. Если `last_id` уже сменился, результат исходной команды неизвестен. Идентификаторы действуют в пределах одного запуска устройства.

Успешная команда подтверждает передачу данных UART. Драйвер выдерживает reset-интервал перед следующей отправкой. Физическую реакцию LED подтвердит отдельная аппаратная проверка. Поле `brightness` отражает фактический уровень с учётом штатного ограничения тока. Поле `color` содержит применённые байты RGB без знака `#`. Например, зелёный запрос `color=00ff00` с фактической яркостью 64 подтверждается значением `004000`. В состояниях `blackout` и `normal` цвет IDENTIFY равен `000000`.

| HTTP | Значение |
|---|---|
| 400 | Неверные параметры, длина или формат |
| 403 | Сессия клиента отсутствует |
| 404 | Активная карта отсутствует |
| 408 | Истекли 5 секунд приёма карты |
| 409 | Команда недопустима в этом состоянии или была отменена |
| 413 | Карта превышает лимит |
| 415 | Требуется `application/octet-stream` |
| 500 | Внутренняя ошибка, отказ хранения или вывода |
| 503 | Компонент недоступен или занята предыдущая команда |
| 504 | Команда принята, результат пока неизвестен |
