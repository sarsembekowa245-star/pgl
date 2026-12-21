#!/usr/bin/env bash
# Упаковка готового ELF. Для полной сборки используй ./linux/build.sh --appimage.
set -euo pipefail
binary=${1:-build-linux/pgl_launcher}
out=${2:-build-linux}
[[ $(uname -m) == x86_64 ]] || { echo 'Поддерживается только x86_64.' >&2; exit 1; }
[[ -x $binary ]] || { echo 'Сначала выполни ./linux/build.sh --appimage' >&2; exit 1; }
for tool in mksquashfs unsquashfs pkg-config ldd; do
    command -v "$tool" >/dev/null || { echo "Не найден $tool" >&2; exit 1; }
done
mkdir -p "$out"
work=$(mktemp -d "$out/.appimage.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
app=$work/PGL.AppDir
lib=$app/usr/lib
mkdir -p "$app/usr/bin" "$lib"
install -m755 "$binary" "$app/usr/bin/pgl_launcher"
if [[ -x $(dirname "$binary")/pgl_web ]]; then
    install -m755 "$(dirname "$binary")/pgl_web" "$app/usr/bin/pgl_web"
fi
cp -R "$(dirname "$0")/../assets/fonts" "$app/usr/bin/fonts"

# GLFW подгружает X11 через dlopen, поэтому ldd самого лаунчера их не покажет.
inputs=("$binary")
for pair in x11:libX11.so.6 xrandr:libXrandr.so.2 xinerama:libXinerama.so.1 \
            xcursor:libXcursor.so.1 xi:libXi.so.6 gl:libGL.so.1; do
    dir=$(pkg-config --variable=libdir "${pair%:*}")
    so="$dir/${pair#*:}"
    install -m755 "$so" "$lib/"
    inputs+=("$so")
done

# Собираем зависимости вместе с парой glibc и её загрузчика из той же системы.
for input in "${inputs[@]}"; do
    LC_ALL=C ldd "$input" > "$work/deps"
    while read -r name arrow path rest; do
        if [[ $arrow == '=>' && $path == not ]]; then
            echo "Не найдена библиотека $name для $input" >&2
            exit 1
        elif [[ $name == /*/ld-linux-x86-64.so.2 ]]; then
            path=$name
            name=ld-linux-x86-64.so.2
        elif [[ $arrow != '=>' || $path != /* ]]; then
            continue
        fi
        if [[ ! -e $lib/$name ]]; then install -m755 "$path" "$lib/$name"; fi
    done < "$work/deps"
done
loader=$lib/ld-linux-x86-64.so.2
"$loader" --inhibit-rpath '' --library-path "$lib" --list "$app/usr/bin/pgl_launcher"

cat > "$app/AppRun" <<'RUN'
#!/bin/sh
set -eu
base=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
lib="$base/usr/lib"
export PGL_FONT_DIR="$base/usr/bin/fonts"
exec "$lib/ld-linux-x86-64.so.2" --inhibit-rpath '' \
    --library-path "$lib:/run/opengl-driver/lib:/usr/lib/x86_64-linux-gnu:/usr/lib64:/usr/lib" \
    "$base/usr/bin/pgl_launcher" "$@"
RUN
chmod +x "$app/AppRun"
cat > "$app/pgl.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=PGL Launcher
Exec=pgl_launcher
Icon=pgl
Categories=Game;
Terminal=false
DESKTOP
cat > "$app/pgl.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <rect width="256" height="256" rx="32" fill="#0089e0"/>
  <g fill="none" stroke="#fff" stroke-width="20">
    <path d="M37 85v119M180 85v75q0 37-34 37q-17 0-28-10M217 51v114"/>
    <circle cx="66" cy="124" r="30"/><circle cx="151" cy="124" r="30"/>
  </g>
</svg>
SVG
ln -s pgl.svg "$app/.DirIcon"

runtime=${APPIMAGE_RUNTIME:-$out/runtime-x86_64}
if [[ ! -f $runtime && -z ${APPIMAGE_RUNTIME:-} ]]; then
    echo 'Загрузка AppImage Type 2 runtime...'
    curl --fail --location --retry 2 --connect-timeout 15 --proto '=https' \
        https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64 \
        -o "$work/runtime"
    runtime=$work/runtime
fi
if [[ ! -f $runtime || $(od -An -tx1 -N6 "$runtime" | tr -d ' ') != 7f454c460201 ||
      $(od -An -tx1 -j18 -N2 "$runtime" | tr -d ' ') != 3e00 ||
      $(od -An -tx1 -j8 -N3 "$runtime" | tr -d ' ') != 414902 ]]; then
    echo "Нужен AppImage Type 2 runtime для x86_64: $runtime" >&2
    exit 1
fi
if [[ $runtime == "$work/runtime" ]]; then
    cp "$runtime" "$out/runtime-x86_64"
fi
image=$work/PGL-x86_64.AppImage
mksquashfs "$app" "$work/payload" -noappend -all-root -comp gzip -processors 2 -no-progress
cat "$runtime" "$work/payload" > "$image"
chmod +x "$image"
unsquashfs -s -o "$(stat -c %s "$runtime")" "$image" >/dev/null
mv -f "$image" "$out/PGL-x86_64.AppImage"
echo "Готово: $out/PGL-x86_64.AppImage"
