# Witchbrew

> **Владелец Witchbrew —** [@LimesKey](https://github.com/LimesKey).

<p align="center">
  <img src="https://raw.githubusercontent.com/luohoa97/witchbrew/main/packaging/banner.svg" alt="Witchbrew" width="460">
</p>

**Witchbrew** — это нативный слой совместимости homebrew и порт среды выполнения Witchbrew для Nintendo Switch (Horizon OS). Он загружает и запускает официальный Android-клиент Roblox для arm64-v8a напрямую на Horizon OS — без Linux, Android или Waydroid — используя собственный загрузчик ELF64, ленивое управление виртуальной памятью, трансляцию Bionic/NDK и аппаратно-ускоренный Mesa 20.1 (nouveau).

> [!WARNING]
> **Экспериментальное ПО:** Этот порт находится в активной разработке. Не используйте свой основной аккаунт Roblox и всегда запускайте на emuMMC с настроенными DNS MITM / Exosphere.

---

## Ключевые возможности

- **Нативное выполнение на Horizon OS** — Напрямую загружает `libroblox.so` (arm64-v8a) в память кода процесса с поддержкой стандартных Android-релокаций и упакованных таблиц RELR/APS2.
- **Полностью автономный инструментарий без зависимостей** — Собирает newlib, libnx, libc++, libc++abi, libunwind, libjnivm, libdrm_nouveau и Mesa 20.1 (EGL / GLESv2) с нуля через ziglang — без предварительно установленного devkitPro.
- **Ленивая виртуальная память и обработка исключений** — Реализует `mmap`/`mprotect` с подгрузкой до 1 МБ по первому обращению через Data Abort-ловушки, сохраняя строгие политики ядра W^X.
- **Аппаратный 3D-рендеринг и звук** — Подключает `ANativeWindow` к `NWindow` через Gallium-драйвер nouveau в Mesa для Tegra X1, звук выводится через `audout`.
- **Полная поддержка Joy-Con и сенсорного экрана** — Сопоставляет контроллеры Switch (стики, триггеры, D-pad, кнопки) и события сенсорного экрана в портативном режиме напрямую с нативными колбэками ввода Roblox.
- **Автоматическая подготовка SD-карты** — Включает `switch/prepare.py` для распаковки `.apk`, split APK или архивов `.xapk`, извлечения SSL-сертификатов и автоматической загрузки настроек клиента.

---

## Предварительные требования

- **Консоль:** Модифицированная Nintendo Switch с Atmosphère (настоятельно рекомендуется emuMMC).
- **Игра для Title Takeover:** Любая установленная игра или картридж (необходима для запуска Homebrew Menu с полным объёмом ОЗУ ~3,2–3,5 ГБ).
- **Файлы клиента Roblox:** Ваш собственный arm64-v8a Roblox `.apk` (с `split_config.arm64_v8a.apk`) или `.xapk`, извлечённый с Android-устройства.
- **Хост сборки:** x86-64 Linux-окружение (нативный Linux, ВМ или WSL2) с ~3–4 ГБ свободного дискового пространства.

---

## Сборка из исходников

### 1. Установите зависимости для сборки

**Arch Linux:**
```bash
sudo pacman -S --needed base-devel git curl python python-zstandard zstd
```

**Debian / Ubuntu / WSL2:**
```bash
sudo apt update && sudo apt install -y build-essential git curl python3 python3-venv python3-pip zstd
pip install zstandard
```

### 2. Клонируйте репозиторий и запустите скрипт сборки

```bash
git clone https://github.com/astolfonx/witchbrew
cd witchbrew
./switch/toolchain/build.sh
```

Первая сборка компилирует весь кросс-инструментарий, libnx, libc++ и Mesa 20.1 (~10 минут на 4 ядрах), запускает набор тестов ядра Unicorn и создаёт `switch/build/witchbrew.nro`.

---

## Подготовка SD-карты

1. Поместите ваш Roblox `base.apk` + `split_config.arm64_v8a.apk` (или единый `roblox.xapk`) в каталог `witchbrew`.
2. Запустите скрипт подготовки:

```bash
mkdir -p card
python3 switch/prepare.py --sd card --nro switch/build/witchbrew.nro roblox.xapk
```

*(Если вы используете split APK вместо `.xapk`, передайте `base.apk split_config.arm64_v8a.apk` в конце).*

3. Скопируйте созданную папку `card/switch/` в корень вашей SD-карты Switch (`sdmc:/`), объединив её с существующим каталогом `switch`.

---

## Запуск на Switch

1. Загрузитесь в Atmosphère с активным интернет-соединением.
2. Удерживайте **R** при запуске любой установленной игры или картриджа, пока не откроется Homebrew Menu.
   > **Важно:** Не запускайте из Альбома (Applet Mode). Witchbrew требуется память Title Takeover (~3,28 ГБ) для загрузки движка.
3. Выберите **Witchbrew** в Homebrew Menu.

---

## Эмулятор (Eden)

В Eden нельзя открыть Homebrew Menu, поэтому для него есть отдельная сборка: эмулятор запускает её напрямую, без Title Takeover.

```bash
./switch/toolchain/build.sh --emulator
python3 switch/prepare.py --sd ~/.local/share/eden/sdmc --nro switch/build/witchbrew-emulator.nro roblox.xapk
```

Затем откройте в Eden файл `sdmc/switch/witchbrew/witchbrew.nro`. В Windows карта лежит в `%APPDATA%\eden\sdmc`; все шаги — в [docs/switch.md](docs/switch.md#emulator) (на английском).

> [!WARNING]
> В Eden v0.2.1 она загрузила `libroblox.so` и остановилась на лимите памяти. На тестовой модели ядра Eden это исправлено, но в самом Eden ещё не проверено. Скорее всего, Eden закроется примерно через минуту после входа в игру: он аварийно завершается на сырых вызовах `svc #0`, описанных в разделе об ограничениях.

---

## Управление

| Nintendo Switch | Действие в Roblox |
|---|---|
| Левый / Правый стики | Движение и камера |
| D-Pad, L, R, ZL, ZR, +, − | Стандартное управление геймпадом |
| B (нижняя) | Подтвердить / Прыжок (раскладка кнопки A) |
| A (правая) | Назад / Отмена (раскладка кнопки B) |
| Y / X | Кнопка X / Кнопка Y |
| Сенсорный экран | Прямой сенсорный ввод (портативный режим) |

При выборе любого текстового поля автоматически вызывается экранная клавиатура Horizon OS.

---

## Обзор архитектуры

| Компонент | Описание |
|---|---|
| `switch/source/elf_load.c` | Собственный загрузчик ARM64 ELF, релокатор RELR/APS2 и резолвер символов |
| `switch/source/vmem.c` | Резервирование виртуальных адресов и аллокатор с подгрузкой по требованию, до 1 МБ за раз |
| `switch/source/exception.c` | Аппаратная ловушка исключений для page fault, сырых ловушек `svc #0` и дампов падений |
| `switch/source/guest_*.c` | Потоки (изоляция Bionic TLS через TPIDR_EL0), epoll/таймеры и POSIX-сисколлы |
| `switch/source/sockets.c` | Слой трансляции BSD-сокетов для HTTPS и UDP-трафика RakNet |
| `switch/source/android.c` | Android NDK (`AAssetManager`, `ALooper`, `ANativeWindow`, EGL/GLESv2) |
| `switch/source/jni_vm.cpp` | Мост JavaVM / JNIEnv на основе libjnivm |
| `switch/source/start.cpp` | Последовательность начальной загрузки движка (AppBridge, GameActivity) и опрос HID-геймпада |
| `switch/tests/horizon.py` | Модель ядра Horizon OS на основе Unicorn для автоматической проверки в CI |

---

## Известные ограничения и устранение неполадок

- **Поведение стокового ядра при `svc #0`:** Roblox иногда выполняет сырые инструкции `svc #0` напрямую. Стоковая Atmosphère очищает регистр x8 при неизвестных SVC, что может вызывать разрывы соединения примерно через ~1 минуту в игре. Для продвинутых пользователей, собирающих собственные бинарники Mesosphere, предоставляется экспериментальный патч ядра (`switch/kernel/keep-x8.patch`).
- **Нет медиакодеков и WebView:** Воспроизведение видео (`AMediaCodec`), голосовой чат и встроенные веб-представления (например, интерактивные капчи при входе) не поддерживаются.
- **Логи и безопасность:** Каждый запуск записывает свежий диагностический лог в `sdmc:/switch/witchbrew/witchbrew.log`. Никогда не делитесь папкой `sdmc:/switch/witchbrew/data/secure/` — в ней хранятся ваши сессионные cookie в открытом виде.

---

## Лицензия и благодарности

- Построено на основе Witchbrew, libnx, Mesa 20.1 (nouveau), libjnivm и Zig/LLVM.
- Файлы патчей ядра в `switch/kernel/` лицензированы под GPL-2.0 в соответствии с libmesosphere от Atmosphère.
