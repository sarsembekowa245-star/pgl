#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
build_type=Release
ui=ON
run=false
appimage=false
use_nix=auto

usage() {
    cat <<'HELP'
Запуск: ./linux/build.sh [параметры] [-- параметры CMake]
  --run           Запустить лаунчер после успешных тестов
  --appimage      Упаковать лаунчер в PGL-x86_64.AppImage
  --debug         Собрать Debug вместо Release
  --backend-only  Собрать библиотеку и тесты без графических зависимостей
  --no-nix        Использовать инструменты из PATH даже на NixOS
  -h, --help      Показать справку
HELP
}

original_args=("$@")
while (($#)); do
    case "$1" in
        --run) run=true ;;
        --appimage) appimage=true ;;
        --debug) build_type=Debug ;;
        --backend-only) ui=OFF ;;
        --no-nix) use_nix=no ;;
        -h|--help) usage; exit 0 ;;
        --) shift; break ;;
        *) printf 'Неизвестный параметр: %s\n' "$1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done
if [[ $ui == OFF && ( $run == true || $appimage == true ) ]]; then
    echo 'Для --run и --appimage нужна сборка с интерфейсом.' >&2
    exit 2
fi

if [[ $use_nix == auto && -e /etc/NIXOS ]] && command -v nix-shell >/dev/null; then
    packages=(cmake gnumake gcc)
    if [[ $ui == ON ]]; then
        packages+=(git pkg-config libGL libx11 libxrandr libxinerama libxcursor libxi qt6.qtwebengine qt6.qtbase)
        if [[ $appimage == true ]]; then packages+=(squashfsTools curl glibc.bin); fi
    fi
    printf -v command_line '%q ' bash ./linux/build.sh --no-nix "${original_args[@]}"
    echo 'Подготовка окружения NixOS...'
    exec nix-shell -p "${packages[@]}" --run "$command_line"
fi

for tool in cmake ctest; do
    if ! command -v "$tool" >/dev/null; then
        echo "Не найден $tool. Установи CMake и зависимости из linux/README.md." >&2
        exit 1
    fi
done

build_dir=build-linux
if [[ $ui == OFF ]]; then build_dir+=-backend; fi
if [[ $build_type == Debug ]]; then build_dir+=-debug; fi
generator=()
if [[ ! -f $build_dir/CMakeCache.txt && -z ${CMAKE_GENERATOR:-} ]]; then
    if command -v ninja >/dev/null; then
        generator=(-G Ninja)
    elif ! command -v make >/dev/null; then
        echo 'Для сборки нужен Ninja или GNU Make.' >&2
        exit 1
    fi
fi

echo "Конфигурация PGL ($build_type, $build_dir)"
cmake -S . -B "$build_dir" "${generator[@]}" "$@" \
    -DCMAKE_BUILD_TYPE="$build_type" -DPGL_BUILD_UI="$ui" -DBUILD_TESTING=ON
cmake --build "$build_dir" --config "$build_type" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
(cd "$build_dir" && ctest -C "$build_type" --output-on-failure)

if [[ $ui == OFF ]]; then
    echo "Бэкенд собран, тесты пройдены. Файлы в $build_dir/"
    exit 0
fi
launcher="$build_dir/pgl_launcher"
if [[ -x $build_dir/$build_type/pgl_launcher ]]; then launcher="$build_dir/$build_type/pgl_launcher"; fi
[[ -x $launcher ]] || { echo "Не найден $launcher" >&2; exit 1; }
echo "Лаунчер собран: $launcher"
if [[ $appimage == true ]]; then
    bash linux/package-appimage.sh "$launcher" "$build_dir"
    launcher="$build_dir/PGL-x86_64.AppImage"
fi
if [[ $run == true ]]; then exec "./$launcher"; fi
