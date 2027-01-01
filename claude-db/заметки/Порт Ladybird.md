---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-30
суть: '2026-12-28 РАБОТАЕТ В ВМ: открывает github.com по HTTPS; дальше скорость, падение hub при выходе, звук, пакет'
---
# Порт Ladybird

2026-12-27 пользователь: «сразу давай нормально доделаем, что не хватает для Ladybird». Цель после него Firefox.

Рецепт: `mk/ladybird/deps.sh [имя ...]` в Test-DIST, исходники в `ports-src/` (в git не идут), результат в `bin/sysroot-dyn/usr`. Общие функции `mk/sysroot/port.sh`, CMake `mk/sysroot/toolchain-dyn.cmake`, meson `mk/sysroot/cross-dyn.ini.in`. Версии только из `vcpkg.json` Ladybird, ICU он требует ровно 78.3. Суммы сверены с vcpkg, кроме ICU (сверена с SHASUM512 проекта), expat и релизного архива libpsl.

Ladybird закреплён на `b118b540` (master 27 декабря): с ним сходятся версии всех собранных библиотек. `mk/ladybird/fetch.sh` берёт коммит из `versions.txt`. В этом master уже нет зависимостей `woff2`, `mimalloc`, `simdjson`, `libxml2`, `libtommath`. `cpptrace`, `libdwarf` и dbus для нас необязательны, Vulkan тоже.

Собрано 2026-12-27: Skia 148, zlib 1.4, ncurses 6.5, libedit, libyuv 1916, libvpx 1.16.0, nghttp3 1.19.0, ngtcp2 1.26.0, заголовки llvm-libc, pdf.js 6.5.438. curl пересобран с HTTP/3. Патчи Ladybird для Skia (18), curl (4) и nghttp2 (1) лежат в `mk/ladybird/patches`.

Проверка в ВМ: `skiatest` и `smalltest` в `~/lb` (`export LD_LIBRARY_PATH=$PWD`), суммы картинки и математики совпали с хостом. `https_http3` сначала падал: ядро не отдавало адрес отправителя в `recvmsg`. С новым ядром весь `smalltest` проходит. `SIGWINCH` при смене размера окна ещё не проверен.

Собрано 2026-12-28, в ВМ не проверено:
- FFmpeg 9.1 с суффиксом `-ladybird` (`deps.sh ffmpeg`): vp8, vp9, dav1d, opus, vorbis, flac, mp3.
- SDL3 3.4.20 (`deps.sh sdl3`): Ladybird берёт из неё только геймпады, поэтому видео, звук и HIDAPI выключены, драйвер не нужен. Геймпадов в системе не будет видно.
- Qt 6.12.0 общими библиотеками с Widgets (`deps.sh qt`), плагин `libqpurec.so`. Positioning не собираем.
- ANGLE не нужен: WebGL у Ladybird включён только на Linux, macOS и Windows, на остальных вырезан.

Сам браузер: `mk/ladybird/build.sh [цель]`, сборка в `bin/ladybird-build`. JIT выключен, звукового бэкенда для нас нет.
- Правки лежат в `ladybird-src/` (в `.gitignore`), снимок в `mk/ladybird/patches/ladybird.patch`. После новых правок снять заново через `git diff`. `fetch.sh` патчи пока сам НЕ накладывает.
- Rust: `mk/ladybird/rust/rustc` подставляет спеку и sysroot. Крейты `libc`, `errno`, `getrandom` x3, `mio`, `socket2` x2, `tokio`, `signal-hook-registry`, `webrtc-util`, `ring` правлены в `ports-src/crates` (там git с исходным состоянием), снимок в `patches/crates.patch`.
- `Cargo.lock` не обновлять через `cargo update`: он притащит чужой `libc`. Вернуть из git и запустить `cargo metadata --offline`.
- `cargo` и `rustc` в `ladybird-src` без `RUSTUP_TOOLCHAIN=stable` качают Rust 1.98. В `rust-toolchain.toml` теперь `stable`.
- Нужны новые ядро (`/proc/self/exe`) и libc.

- WebGL заменён заглушкой `OpenGLContextUnavailable.cpp`.
- В Ladybird PR от посторонних не принимают, порт держим у себя.

**Первая страница в ВМ 2026-12-28 22:40** (`~/.cache/purec-vm/ladybird-first-page.png`). Лежит в госте в `~/ladybird`, запуск: `. ./env.sh; bin/ladybird адрес`. Новая libc пока только рядом с браузером (`~/ladybird/lib/libpurec.so.2`), пакет `libc-1.1.0-7` в госте старее её: переставить.

Что чинили по дороге: номер потока в `AK/ThreadID.cpp`, общая память через `memfd_create`, а в libc права в `mkdir`, `EEXIST`, каталоги в `open` и сокеты в `fstat`.

Осталось:
- Квадраты вместо букв в интерфейсе: Qt не заходит в подпапки `/usr/share/fonts`, в `env.sh` прописан `QT_QPA_FONTDIR=/usr/share/fonts/purec`, помогло. Чинить по-хорошему в плагине `purec`.
- `irq: storm? vector=0x0e 5170/s` в serial при работе браузера, не разбирался.
- HTTP по IP работает. HTTPS (github.com) зависал: `mio` был на `poll`, а `AsyncFd` в tokio требует фронтового режима. Переведён на `epoll`, в ядре добавлен счётчик событий сокета (`sock_poll_generation`). **GitHub открывается** (2026-12-28 23:09, `~/.cache/purec-vm/ladybird-github.png`).
- `Unable to create disk cache`: имя папки в 64 символа не влезало в `base[64]` ext2, исправлено.
- Белая страница «через раз» (2026-12-28): `net`, `render`, `gpu` спят без единого вызова. Потерянный `EPOLLOUT` у канала и unix-сокета, счётчик теперь `wait_queue_wakes`. Не проверено. Ловушка: `hang.sh` и `att.sh` (`trace -p`).
- Белая страница при полностью загруженной вкладке: `TransportSocket: send failed: Invalid argument`. Предел 32 части в `sendmsg` ядра, Ladybird шлёт до 64 (`MAX_FRAMES_PER_SEND`). Поднят до 1024, проверено в ВМ (`iov.py`), `send failed` ушёл.
- **ОТКРЫТО, Gemini, 2027-01-01.** `gemini.google.com/app` не открывается и без окна: `ladybird --profile-path=ПАПКА --headless=text URL`. Там же `/robots.txt`, `google.com`, `example.com` открываются за 2–4 с, `curl` качает `/app` (851 КБ) за 0,35 с. Сеть, TLS и HTTP/2 исключены. Страница 1 МБ с хоста работает, маленькая со всеми заголовками Gemini (30 КБ) тоже.
  - С `--stats-log-dir=ПАПКА` видно: `requests.transfer_leases` остаётся 1, новый `render` документ не создаёт. Ответ получен, но не передан странице.
  - Один раз в сокете Google лежали 56437 непрочитанных байт минуту подряд. Причина не найдена: `epoll`, `pipe`, `unix` прочитаны, явной потери события нет. В `epoll_commit` есть гонка с `EPOLL_CTL_MOD` из другого потока, не доказано, что дело в ней.
  - **Исключено на чистой ВМ 2027-01-01** (свой HTTP/2-сервер на node, по одному запуску): заголовки 12, 18 и 30 КБ, `103 Early Hints`, `Set-Cookie`, страница 1 МБ. Сама страница `/app`, отданная с хоста, открывается со скриптами.
  - `--headless=text` врёт: ждёт ровно запрошенный адрес (`load_page_for_info_and_exit`), после перенаправления висит вечно, хотя страница нарисована. Для проверок брать `--headless=screenshot --screenshot-delay=N --screenshot-path=Ф`.
  - `trace -f` не пишет детей после `execve`, к ним цепляться через `trace -p` (сервер с задержкой ответа даёт время).
  - Прежний пункт, уже сделано: отдать с хоста саму страницу `/app` (как есть, в `br`, без скриптов) и настоящую с `--disable-scripting`.
  - `--temporary-profile` после `kill` оставляет папку в `/tmp`, процессы-дети тоже остаются. Для серии прогонов брать `--profile-path`.
- **ОТКРЫТО: тяжёлая страница не рисуется** (github.com/PureC-OS/PureC-OS), на экране остаётся прежняя. Повторяется: `nav.sh` + `jump.html` (переход через 4 с). Простые страницы и страница с PNG работают, переход между ними тоже. Процессы живы, IPC данные доставляет, `ladybird-gpu` простаивает. Через 5 с в логе `HTMLParserEndState: timed out in phase 3`. Версия, не доказана: какой-то ресурс (CSS или JS) не докачивается, и `render` ждёт его, не рисуя. Дальше: узнать, какой запрос висит в `ladybird-net`.
- Осторожно с выводами: `trace -p` цепляется не ко всем (копии надо гасить), пустой файл не значит «спит». Скрипт `att2.sh` делает это правильно.
- Кандидат на скорость: буфер unix-сокета в ядре всего 16 КиБ (`UNIX_PAGES 4`).
- Холодный старт около 10 с: с диска читается больше 300 МБ библиотек. Скорость не разбирали.
- Аватарки не показывались: `Could not map a decoded image: fcntl: EPERM`. C++ ставит печать на общую память, а Rust создавал её через `shm_open` без печатей. Переведено на `memfd_create` (`LibCore/Rust/src/system.rs`), PNG в ВМ показывается. `F_SEAL_WRITE` в ядре нет.
- `ladybird-hub` падает при закрытии (`exception=13`, SIGSEGV), не разбирался.
- Трассировка: `net.sh` в госте (`trace -f`), `awk` в госте нет.
- Интернет, звук, пакет, наложение патчей в `fetch.sh`, часовой пояс (`errno 95`).

Как искать исходники: baseline vcpkg `50148a28eff131ab790ec49383ac5d27ebb2ea59`. `versions/x-/имя.json` даёт `git-tree` версии, в нём `portfile.cmake` с REPO, REF и SHA512. Свои рецепты Ladybird (angle, skia, ffmpeg, curl, llvm-libc) лежат у него в `Meta/CMake/vcpkg/overlay-ports`, смотреть сначала туда. Skia: `google/skia` `e7c90ecca9444fe09598f1630ab7cee2c0ee027a`.

Тесты: `mk/ladybird/tests/texttest.cpp` и `deptest.cpp`, `mk/cxx/tests/shtest.cpp`. В госте запускать с `LD_LIBRARY_PATH` на папку с `.so`, путь только абсолютный.

Skia: `gn` лежит в `bin/host-tools` (пакет Arch, в систему не ставился). 18 патчей Ladybird склеены в `mk/ladybird/patches/skia-148.patch`. GL, X11, Vulkan и кодеки картинок выключены. `mk/ladybird/skia-config.cmake` даёт цель `unofficial::skia::skia`. Vulkan у Ladybird необязателен.

Грабли:
- `SIGWINCH` в libc без нового ядра опасен: пересобранный терминал шлёт его шеллу, а старое ядро по незнакомому сигналу завершает процесс. Сначала ядро, потом терминал.
- В госте нет `tar`, файлы качать по одному.
- Библиотеки, которые включают AVX без проверки OSXSAVE, падают с SIGILL: Opus, выключено `OPUS_X86_MAY_HAVE_AVX2=OFF`. Лечится AVX в ядре.
- meson передаёт пустой `-Wl,-rpath,`, он съедает следующий аргумент. Обёртка его выкидывает.
- `example.com` роутер отдаёт как NXDOMAIN, для проверок брать `kernel.org`.
- SQLite собран без WAL, а Ladybird его, возможно, захочет.

Связано: [[Порт FFmpeg]], [[Порт Rust]], [[Порт Qt 6.12.0]], [[Порт C++ стдлиб (libc++)]].

**Видео (2026-12-29, пользователь: не играет ни на YouTube, ни на других сайтах).** Разобрано по коду, не чинено: во FFmpeg `-ladybird` нет H.264 и AAC (в Linux он берёт их из системного FFmpeg, у нас этот путь выключен по `target_os`), и нет звукового бэкенда (`PlatformAudio.cpp`: `No platform audio backend`). YouTube умеет VP9 и Opus, они у нас есть.
Улика по открытому багу: на странице репозитория иногда съезжает вёрстка и цвета, YouTube при этом открывается. Похоже на недокачанный CSS.

**Пакет (2026-12-30):** `ladybird-0.1.0.20261227-1` ставится через `pkg` и работает без `env.sh`. Рецепт `mk/pkg/dynports.py`, версия по дате коммита.
