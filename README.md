# PGL Launcher

PGL — лаунчер и менеджер аддонов для Garry’s Mod под Windows и Linux. Интерфейс приложения на Dear ImGui, английский.

Проект в разработке. Собираются backend `pgl_backend`, UI `pgl_launcher` и тесты. [Макет интерфейса](design/mockup.html) можно открыть в браузере.

## Поиск игры

PGL ищет папку `GarrysMod` без учёта регистра и проверяет, есть ли внутри файл `garrysmod/gameinfo.txt`. Автопоиск ограничен четырьмя уровнями вложенности.

Если поиск ничего не нашёл, в библиотеку можно передать путь вручную. Выбирайте корневую папку игры, даже если она переименована. Например, для такой установки нужен путь `D:\Games\GMod`.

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
- Запуск игры через Steam, установка аддонов через SteamCMD в фоновом потоке.
- Путь к игре и SteamCMD сохраняются в пользовательский конфиг.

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

Нужны X11/OpenGL-заголовки и библиотеки, например в Debian/Ubuntu:

```sh
sudo apt install build-essential cmake ninja-build \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
  libgl1-mesa-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
```

Готовый файл: `build/pgl_launcher`.

## Тесты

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
