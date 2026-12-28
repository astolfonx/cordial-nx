# Witchbrew

**Witchbrew** — homebrew-порт для Nintendo Switch, который напрямую загружает Android ARM64 движок Roblox (`libroblox.so`) на Horizon OS без эмуляции и без devkitPro.

> **Статус:** экспериментальный проект в разработке.
>
> - **В Eden v0.2.1:** `libroblox.so` (движок `2.750.0.2046`) загружается, выполняет 604 933 релокации без единого неразрешённого импорта, запускает 2 376 конструкторов, проходит `JNI_OnLoad`, `configure()` и все `lifecycle_callbacks()` до `nativeOnPostResumed ok`. Дальше падает сам Eden: сначала в `dynarmic` (нереализованная инструкция `MRS`), затем в `Service.NVDRV`.
> - **На реальной консоли Nintendo Switch:** пока не проверялось.

## Что нужно

- Собственный Android APK / XAPK / split APK Roblox с файлом `lib/arm64-v8a/libroblox.so` (в репозиторий не входит).
- Для сборки:
  - **Linux:** `git`, `make`, `gcc`, `python3` (с `venv`).
  - **Windows (MSYS2 UCRT64):** `git`, `make`, `gcc`, `flex`, `bison`, `m4`, `patch`, `diffutils`, `mingw-w64-ucrt-x86_64-zig`, `mingw-w64-ucrt-x86_64-python`, `mingw-w64-ucrt-x86_64-meson`, `mingw-w64-ucrt-x86_64-python-mako`, `mingw-w64-ucrt-x86_64-python-setuptools`.

devkitPro не нужен: `switch/toolchain/build.sh` сам собирает тулчейн на базе Zig (clang/lld), newlib, libnx, libc++ и Mesa из исходников.

## Сборка

### Для консоли (Atmosphère + hbmenu)

```bash
./switch/toolchain/build.sh
```

Результат: `switch/build/witchbrew.nro`.

### Для эмулятора (Eden)

Эмуляторы запускают NRO напрямую без hbmenu (title takeover) и не доставляют data-abort исключения в код программы. Флаг `--emulator` включает немедленное выделение памяти при `mmap`/`mprotect`:

```bash
./switch/toolchain/build.sh --emulator
```

Результат: `switch/build/witchbrew-emulator.nro`.

Чтобы пересобрать только порт (когда тулчейн уже собран):

```bash
./switch/toolchain/build.sh [--emulator] port
```

### Зависимости в MSYS2 UCRT64

```bash
pacman -S --needed git make gcc flex bison m4 patch diffutils \
  mingw-w64-ucrt-x86_64-zig mingw-w64-ucrt-x86_64-python \
  mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-python-mako \
  mingw-w64-ucrt-x86_64-python-setuptools
```

## Подготовка SD-карты

Распакуй свой APK/XAPK скриптом `switch/prepare.py`:

```bash
python3 switch/prepare.py --sd card --nro switch/build/witchbrew-emulator.nro путь/к/roblox.xapk
```

Скопируй содержимое папки `card/` на SD-карту Switch (или в папку `sdmc/` эмулятора Eden).

- На **консоли** открывай hbmenu в **полном режиме памяти** (удерживай **R** при запуске любой игры; в режиме апплета из Альбома памяти не хватит) и запускай `witchbrew.nro`.
- В **Eden** добавь `sdmc/switch/witchbrew` как папку с играми и запускай `witchbrew.nro`.

Лог работы пишется в `sdmc:/switch/witchbrew/witchbrew.log`.

## Структура репозитория

| Путь | Описание |
| --- | --- |
| `switch/source/` | Слой Horizon OS: загрузчик ELF, виртуальная память (`vmem.c`), потоки, сисколлы, сокеты, аудио, старт JNI, заглушки Android |
| `switch/toolchain/` | Скрипт сборки и обёртки для Zig/clang/newlib/libnx/Mesa |
| `switch/tests/` | Модель ядра (`horizon.py`) и тесты релокаций/памяти |
| `switch/prepare.py` | Подготовка `sdmc:/switch/witchbrew` из твоего APK/XAPK |
| `switch/kernel/` | Опциональный патч Atmosphère для сырых `svc #0` (`keep-x8.patch`) |
| `native/` | C++ JNI-мост (`libjnivm`-привязки для классов Android/Roblox) |
| `third_party/` | Сабмодули (`libjnivm`, `mcpelauncher-linker`) |
| `patches/` | Патч, применяемый к копии `libjnivm` при сборке |
| `docs/switch.md` | Подробная техническая документация |

## Что не реализовано

- Декодирование видео / MediaCodec / AImageReader (честно возвращают ошибку)
- WebView, голосовой чат, заряд батареи, IPv6

## Лицензия

GPL-3.0-or-later. См. `LICENSE`, `NOTICE` и `THIRD-PARTY-NOTICES.md`.
