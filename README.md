# PGL Launcher

PGL — лаунчер и менеджер аддонов для Garry’s Mod под Windows и Linux. Интерфейс приложения на Dear ImGui, английский.

Проект в разработке. Собираются backend `pgl_backend`, UI `pgl_launcher` и тесты. [Макет интерфейса](design/mockup.html) можно открыть в браузере.

## Поиск игры

PGL ищет папку `GarrysMod` без учёта регистра и проверяет, есть ли внутри файл `garrysmod/gameinfo.txt`. На Linux сначала проверяются стандартные пути Steam, включая скрытые папки. Общий поиск ограничен четырьмя уровнями вложенности. Steam для поиска не требуется.

Вручную можно выбрать корневую папку игры или вложенную папку `garrysmod` с файлом `gameinfo.txt`. Например, для такой установки нужен путь `D:\Games\GMod`.

```text
D:\Games\GMod
└── garrysmod
    ├── gameinfo.txt
    └── addons
```

## Интерфейс

- Фоновый автопоиск без блокировки окна; при старте показывается состояние поиска.
- Ручной выбор папки игры с проверкой через `gmod::validate_selection` и сообщением об ошибке для неверного пути.
- Вкладки Play, Workshop, Addons, Settings и About.
- Прямой запуск игры или запуск через Steam. Для загрузки аддонов используется SteamCMD.
- Путь к игре и SteamCMD сохраняются в пользовательский конфиг.

## Запуск игры

Выбери режим в Quick launch или Settings и нажми Play. PGL запоминает режим, параметры прямого запуска и настройку сворачивания.

- **Direct** запускает игру из выбранной папки. В Linux сначала проверяются нативные файлы. Для Windows-версии PGL ищет Proton Experimental с установленным Steam Linux Runtime и существующим префиксом игры, затем Wine. Параметры с пробелами заключай в двойные кавычки. Сама игра может потребовать Steam.
- **Steam** отправляет клиенту запрос на запуск приложения 4000. Параметры для этого режима настраиваются в Steam.

На NixOS для Proton нужен стандартный набор системных путей. Если в системе нет `/usr/bin/true`, PGL использует `steam-run`. Если команда не установлена, PGL запускает её через `nix shell nixpkgs#steam-run-free`. Первая загрузка может занять время и требует подключения к сети.

## Аддоны из Steam Workshop

Модуль принимает ссылку на страницу аддона или его числовой ID, запускает SteamCMD с анонимным входом и устанавливает файл в `garrysmod/addons/pgl_<ID>.gma`. Если такой файл уже есть, модуль пропускает загрузку.

Поддерживаются отдельные аддоны с одним архивом `.gma`, доступные для анонимной загрузки. Установка локальная, без подписки и автоматических обновлений. Коллекции, зависимости и старые архивы `.bin` пока не поддерживаются.

[Инструкция по подключению SteamCMD и обработке ошибок](WORKSHOP.md)

## Сборка

Понадобятся CMake 3.16 или новее и компилятор с поддержкой C++17. UI-зависимости (GLFW и Dear ImGui) скачиваются автоматически через CMake FetchContent.

### Windows

Подойдёт MinGW-w64 (например, WinLibs) или Visual Studio с C++ workload.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release
```

Готовый файл: `build/pgl_launcher.exe`.

### Linux

Для сборки **AppImage** выполни `./linux/build.sh --appimage`. Готовый файл появится в `build-linux/PGL-x86_64.AppImage`.

Из корня проекта запусти `./linux/build.sh`. На NixOS скрипт подготовит окружение через `nix-shell`. После сборки и тестов лаунчер появится в `build-linux/pgl_launcher`.

Для сборки и запуска используй `./linux/build.sh --run`, для проверки бэкенда без интерфейса — `./linux/build.sh --backend-only`. [Зависимости и параметры сборки](linux/README.md)

## Тесты

Скрипт Linux запускает тесты автоматически. Для ручной сборки в каталоге `build` выполни следующую команду.

```sh
ctest --test-dir build --output-on-failure
```

Тест создаёт временную папку игры и имитирует работу SteamCMD. Для него не нужны установленная игра, SteamCMD или доступ к сети.

## Журнал Workshop

В журнале сохраняются время операции в UTC, ID аддона и результат установки. В начале и конце файла — ASCII-портрет Серости.

| Система | Путь к журналу |
| --- | --- |
| Windows | `%LOCALAPPDATA%\PGL\workshop.log` |
| Linux | `$XDG_STATE_HOME/pgl/workshop.log` или по умолчанию `~/.local/state/pgl/workshop.log` |

## Структура

```
CMakeLists.txt        сборка backend, UI и тестов
src/gmod_finder.hpp   поиск и проверка установки Garry's Mod
src/workshop.cpp      установка аддонов через SteamCMD
src/workshop.hpp
src/workshop_log.cpp  журнал операций Workshop
src/main.cpp          интерфейс на Dear ImGui + GLFW
tests/                тесты backend
design/               HTML-макет интерфейса и его описание
```
