# Linux build

The Linux binary is built by GitHub Actions on every push to `main`:

**Actions → Build → Linux x64 → Artifacts → `pgl_launcher-linux-x64`**

The artifact requires a GitHub sign-in to download; the API rejects anonymous
downloads with HTTP 401. After downloading, unpack `pgl_launcher` into this
folder together with pgl_web and the fonts directory.

## Локальная сборка

Из корня репозитория запусти `./linux/build.sh`. Скрипт собирает Release,
запускает тесты и выводит путь к файлу `build-linux/pgl_launcher`.
Чтобы сразу открыть лаунчер после тестов, используй `./linux/build.sh --run`.

На NixOS скрипт автоматически запускает `nix-shell` с зависимостями.
Если окружение уже настроено, передай `--no-nix`. На Debian и Ubuntu
один раз установи инструменты сборки и заголовки X11 и OpenGL.

```sh
sudo apt install build-essential cmake git pkg-config libx11-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev qt6-webengine-dev
```

Скрипт выбирает Ninja, если он доступен, иначе использует Make.
При первой сборке интерфейса CMake скачивает GLFW и Dear ImGui с GitHub.
Если исходники уже есть на диске, их можно указать явно.

```sh
./linux/build.sh -- -DFETCHCONTENT_SOURCE_DIR_GLFW=/path/to/glfw \
  -DFETCHCONTENT_SOURCE_DIR_IMGUI=/path/to/imgui
```

Для работы над бэкендом достаточно `./linux/build.sh --backend-only`.
Этот режим собирает библиотеку и запускает тесты в `build-linux-backend/`
без загрузки GLFW и ImGui. SteamCMD и сама игра для тестов не нужны.

Параметр `--debug` включает отладочную сборку в отдельной папке с суффиксом
`-debug`. По умолчанию сборка использует четыре параллельные задачи.
Их число можно изменить, например `CMAKE_BUILD_PARALLEL_LEVEL=2 ./linux/build.sh`.

## AppImage для Linux x86_64

Из корня проекта выполни одну команду.

```sh
./linux/build.sh --appimage
```

После сборки и тестов появится `build-linux/PGL-x86_64.AppImage`. Чтобы сразу
запустить именно этот файл, добавь `--run`. Для запуска без монтирования FUSE
используй `./build-linux/PGL-x86_64.AppImage --appimage-extract-and-run`.

На NixOS скрипт добавляет инструменты упаковки в окружение сборки. На Debian
и Ubuntu дополнительно установи `sudo apt install curl squashfs-tools`.
При первой упаковке скрипт скачивает [AppImage Type 2 runtime](https://github.com/AppImage/type2-runtime/releases/tag/continuous)
в каталог сборки. Можно передать готовый runtime через
`APPIMAGE_RUNTIME=/путь/к/runtime-x86_64 ./linux/build.sh --appimage`.

Внутри находятся лаунчер, загрузчик и библиотеки. Для работы нужны графическая
сессия X11 или XWayland и драйвер OpenGL. SteamCMD устанавливается отдельно.

## Браузер Workshop

При наличии Qt 6 WebEngine Widgets (6.2 или новее) CMake собирает `pgl_web`
рядом с лаунчером. Параметр `-- -DPGL_WEB=OFF` отключает сборку браузера.
AppImage включает вспомогательный процесс. Для его работы нужны библиотеки,
плагины и ресурсы Qt WebEngine из системы сборки. На NixOS пути к ним
ссылаются на Nix Store. Если на другом компьютере их нет, пересобери
приложение на нём или используй **Install by link**.
