---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-12-04
суть: '4.1.1 апстрим, mk/openssl, purec.conf через --config; TLS 1.3 + asm + speed РАБОТАЮТ в ВМ 2026-12-04; alarm/itimer и фикс sigreturn'
раньше: project_openssl_port
---
# Порт OpenSSL

2026-12-04 пользователь решил портировать OpenSSL, работать с апстримом без форка. Клон в /openssl (тег openssl-4.1.1, в .gitignore), mk/openssl/fetch.sh клонирует тег.
- Цель purec-x86_64 описана в mk/openssl/purec.conf и подключается через `Configure --config=`, исходники OpenSSL не патчатся. Сборка вне дерева исходников, в bin/openssl-build.
- Опции: no-shared no-module no-dso no-asm no-async no-ktls no-tests no-docs no-uplink no-secure-memory. В 4.x no-afalgeng устарела, no-apps-ui не существует.
- Libc: добавлен EPROTO 71 (errno.h + строка в string.c). _GNU_SOURCE НЕ задавать: у нас strerror_r в варианте XSI.
- Энтропию RAND берёт через getentropy → getrandom (есть ещё запасной /dev/urandom). openssldir=/etc/ssl, CA-бандл curl лежит в /etc/ssl/cert.pem.
- На выходе libssl.a и libcrypto.a в bin/ns-stage, программа bin/programs/openssl (6 МБ, статическая). Подключено в `make ports` (mk/main.mk).
- Открытый вопрос: переводить curl и git с wolfSSL на OpenSSL? Пакет в Trusted пока не делали. CHANGELOG написан 2026-12-04.

**2026-12-04 ПРОВЕРЕНО в ВМ PureC-DIST:** version, rand, dgst, `s_client -4 -connect github.com:443 -CAfile /etc/ssl/cert.pem` → TLSv1.3 и Verification OK. Пришлось чинить libc: FIONBIO в sys/ioctl.h, ioctl(FIONBIO) через fcntl (tty.c). Это в сабмодуле Core-Programs.
Грабли: генерируемые заголовки OpenSSL создаются с правами 0444, поэтому в stage копировать через install -m 644. Строка `compiler:` в `version -a` берётся из buildinf.h первой сборки и может быть устаревшей. example.com в сети пользователя резолвится в 0.0.0.0 (и на хосте тоже), для проверки брать github.com.
Ещё не сделано: alarm() в libc заглушка (`speed` висит); getaddrinfo на пустой ответ возвращает 0.0.0.0, а connect на 0.0.0.0 висит без тайм-аута. mk/openssl закоммичен пользователем в 79ffe4e, правки libc и CHANGELOG ещё не закоммичены.
**2026-12-04, ассемблер:** включён (`asm_arch x86_64`, `-DL_ENDIAN` в purec.conf, `no-asm` убран), проверен в ВМ: s_client OK, SHA-256 совпадает с хостом. Ядро сохраняет FPU через fxsave, OSXSAVE=0, поэтому AVX/AVX2/512 OpenSSL выключает сам. Чтобы их включить, нужен XSAVE в ядре (fpu.c). build_libs и build_programs нельзя запускать в одном make -j: гонка генерации .s. alarm/setitimer делает субагент (ядро ITIMER_REAL + libc).

**2026-12-04, alarm ГОТОВ и ПРОВЕРЕН в ВМ:** ITIMER_REAL в ядре (src/kernel/time/itimer.c, syscalls 238/239, поток ядра itimer), alarm/setitimer/getitimer/ualarm в libc. Второй баг: трамплин __purec_sigreturn в libc/signal.c вызывал старый номер 338 → EPERM → SIGSEGV после ЛЮБОГО обработчика сигнала. Теперь там SYS_SIGRETURN (61). speed: sha256 ~2,3 ГБ/с, AES-128-GCM ~5,6 ГБ/с. Ядро ставил пакетом kernel-2.1.0-1 (pkg -U). mkinitcpio при этом выдал «kernel-fallback.ver: Bad file descriptor», не разбирался. Не закоммичено: ядро и libc (itimer, sigreturn), mk/openssl (asm, install, разнесённые make), CHANGELOG.
