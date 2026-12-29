---
тип: заметка
тема: система
статус: готово
обновлено: 2026-11-18
суть: 'userland вынесен из ядра, libc остаётся, ISO как pacstrap'
раньше: project_core_programs
---
# Core-Programs и ISO из пакетов

2026-11-18 решение пользователя: src/programs уезжает в репо PureC-OS/PureC-OS-Core-Programs (сабмодуль programs/PureC-OS-Core-Programs), история перенесена git subtree split (1412 коммитов, запушено). В ядре остаётся базовое: драйверы, TTY, паника и т.д. libc (src/libc, ~18k строк) ПОКА остаётся в репо ядра — не трогать.
ISO собирается из пакетов (как pacstrap): host pkg --root staging -U пакетов core (init, sh, coreutils, net-tools, disk-utils, accounts, system, installer, core-tests, meta base). Реализует фоновый агент; не закоммичено, проверить в ВМ (особенно установщик).
