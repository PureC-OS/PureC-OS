---
тип: заметка
тема: графика
статус: готово
обновлено: 2026-12-08
суть: 'СТАРТ 2026-12-08: netd для Wi-Fi, fontdue, TOML-конфиги, videod v4 (режим/буфер/DnD), агенты'
раньше: project_rust_desktop_v3
---
# Rust-стол v3, переделка

2026-12-08, после установки V2.2.0 на железо, пользователь сказал «переделываем Rust-стол полностью» (это и есть слово для [[План userspace v3]]).

Решения пользователя (AskUserQuestion):
- Wi-Fi для обычного пользователя: **через netd** (root-демон, unix-сокет, как NetworkManager). Ядро НЕ ослаблять. Причина бага «Wi-Fi scan failed» в Settings: sys_wifi_scan/connect требуют root или CAP_NET_ADMIN (src/kernel/syscall/sys/common.c wifi_allowed), а Settings/стол работают под пользователем. «No Wi-Fi adapter» в Settings по коду ядра не объяснён, проверить в ВМ.
- Шрифты: **fontdue / ttf-parser** (готовые крейты, не свой парсер).
- Конфиги стола: **TOML** в ~/.config/purec/desktop/ (темы, монитор, позиции иконок, панель), /config как системные умолчания.
- videod расширить: **смена режима на лету + событие SCREEN, буфер обмена, drag & drop** (перечитывание конфига НЕ выбрано).

Хотелки к столу: сохранять позиции иконок, чёткая сетка без наложения, нормальные шрифты, личные конфиги с темами и монитором, окно пароля Wi-Fi в попапе сети; плюс старые пожелания из [[План userspace v3]] (сеть Ethernet/Wi-Fi в панели, Пуск с иконкой, батарея).

Факты: userspace — no_std, target x86_64-unknown-none, статически с libpurec.a и libvb.a, alloc раньше не использовался; около 6200 строк. videod около 2200 строк C (video-backend/). Settings — C на libpg (programs/PureC-OS-Settings, src/sysapi.c → pc_wifi_*), динамически с libpurec.so.2.

**How to apply:** агенты Sonnet в фоне без коммитов (см. [[Правила]]), три независимых куска: videod v4 / netd+libc Wi-Fi / новый стол. Проверять в ВМ самому до «готово» ([[Правила]]).

**Статус 2026-12-08 ~13:07 (проверка в ВМ PureC-DIST, ничего не закоммичено мной):**
- Стол 3.0.0 + videod 1.3.0 ЗАПУСТИЛИСЬ в ВМ: сетка, DejaVu, трей, стрелки+Enter работают. Баги: позиция иконки не сохраняется после перезапуска стола; Super не открывает Пуск.
- Починено мной: ABI libvb — новые поля вынесены в `struct vb_event_ex` + `vb_next_event_ex` (старый `vb_event` не тронут, libpg/Settings ломались); Rust vb crate переведён на _ex.
- libc: pc_wifi_list/status БЕЗ фолбэка в netd (netd звал сам себя → deadlock); pc_netd_call ждёт ответ с poll-таймаутом NETD_REPLY_TIMEOUT_MS=40000.
- netd убивался SIGPIPE при записи ответа закрывшемуся клиенту → signal(SIGPIPE, SIG_IGN).
- КОРЕНЬ зависаний (трасса netd в ВМ): sys_wifi_* в ядре возвращали голый -1, а KERR_PERM=1 → «нет адаптера» выглядело как EPERM → libc шла в netd → netd (root) получал тот же -1 → звал сам себя → ждал до таймаута клиента. Починено: ядро src/kernel/syscall/sys/wifi/wifi.c возвращает -KERR_NODEV/INVAL/FAULT/AGAIN/IO (ядро собрано, в ВМ НЕ поставлено); libc фолбэк в netd только если getuid()!=0; iwxctl больше не режет не-root (rejected() печатает про netdev/wheel на -KERR_PERM).
- 13:29 ПРОВЕРЕНО в ВМ (после reset с диска): Settings открываются сразу, без чёрного окна (новые libc+netd, ядро ещё старое). ISO из привода PureC-DIST извлечён (emptydrive), чтобы reset грузил диск; вставить обратно через VBoxManage storageattach IDE port 0 device 0 --type dvddrive --medium PureC-OS-Test-DIST/out/purec-test-dist.iso.
- Баг videod v4: после restart display-manager (без restart videod) клавиатура не доходит до окна login, мышь работает: фокус не переназначается после ухода клиента.
- Хвосты: Settings вызывает скан синхронно при построении страницы (чёрное окно, пока netd молчит); iwxctl сам режет не-root до netd; после systemctl restart netd остаётся осиротевший resolved (держит :53); tmpfs mkdir существующего каталога даёт EIO вместо EEXIST.
- В госте: `trace` = консольный трассировщик, `strace` = GUI Syscall Tracer.
