# Linux build

The Linux binary is built by GitHub Actions on every push to `main`:

**Actions → Build → Linux x64 → Artifacts → `pgl_launcher-linux-x64`**

The artifact requires a GitHub sign-in to download; the API rejects anonymous
downloads with HTTP 401. After downloading, unpack `pgl_launcher` into this
folder and commit it.

## Local build

On a Linux machine (or WSL with a distribution installed):

```sh
chmod +x linux/build.sh
./linux/build.sh
```

The executable appears at `build-linux/pgl_launcher`.

## Requirements

- CMake 3.16+ and a C++17 compiler
- X11 and OpenGL development packages (installed by the script on Debian/Ubuntu)
- SteamCMD for Workshop downloads
