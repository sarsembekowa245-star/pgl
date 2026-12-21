# Установка аддона из Workshop

Подключите библиотеку `pgl_backend` к приложению через
`target_link_libraries(имя_приложения PRIVATE pgl_backend)`.
Нужен установленный [SteamCMD](https://developer.valvesoftware.com/wiki/SteamCMD).
Передавайте абсолютный путь к доверенному клиенту из настроек, например
`C:\SteamCMD\steamcmd.exe` или `/home/user/steamcmd/steamcmd.sh`.

На кнопку «Установить» привяжите вызов в фоновом потоке. Запросы к одному
экземпляру SteamCMD выполняйте последовательно. Пока SteamCMD работает,
функция ждёт завершения процесса.

```cpp
#include "workshop.hpp"

// game — проверенный корень игры, steamcmd — путь к клиенту.
// item — строка с числовым ID или ссылкой на страницу аддона.
auto result = gmod::workshop::install(game, steamcmd, item);
```

| Статус | Действие интерфейса |
| --- | --- |
| installed | Обновить список аддонов. Путь лежит в result.file |
| already_installed | Показать существующий файл. Повторной загрузки нет |
| invalid_item | Попросить ID или ссылку вида https://steamcommunity.com/sharedfiles/filedetails/?id=123 |
| invalid_game | Попросить выбрать корень игры или вложенную папку garrysmod |
| client_unavailable | Проверить путь и права запуска SteamCMD |
| download_failed | Проверить сеть и доступность аддона для анонимной загрузки |
| unsupported_content | Сообщить, что нужен одиночный архив GMA |
| filesystem_error | Проверить свободное место и права записи |

SteamCMD запускается с анонимным входом для Garry’s Mod (4000). Steam может
отказать в загрузке. Пароли модулю не нужны. Установка локальная, без подписки,
автообновления, коллекций, зависимостей и распаковки старых файлов .bin.
Файл появляется в `garrysmod/addons/pgl_<ID>.gma`. Проверяются расширение,
минимальный размер и сигнатура GMAD. Это не проверка безопасности кода аддона.
Устанавливайте контент только из доверенных источников.

## Проверка без сети

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Тест подменяет SteamCMD отдельным процессом и использует временную папку игры.
