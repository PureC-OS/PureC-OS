---
тип: заметка
тема: система
статус: готово
обновлено: 2026-11-26
суть: '2026-11-26: setuid в ядре, логика в /usr/bin/sudo + sudoers по образцу Arch, без фоллбеков'
раньше: project_sudo
---
# sudo как в Linux

2026-11-26 решение пользователя: sudo «как в Linux». Ядро про sudoers НЕ знает, только механизм: ruid/euid/suid, S_ISUID/S_ISGID в execve, проверки по euid, setresuid/geteuid и т.п. Ядерный SYS_SUDO/sudo_elevate удаляется (отменяет решение 2026-11-12 «sudo системным вызовом без setuid»).
Никаких фоллбеков: нет /etc/sudoers → sudo отказывает.
Образец — Arch пользователя: /etc/sudoers (root ALL=(ALL:ALL) ALL, %wheel закомментирован, Defaults secure_path, @includedir /etc/sudoers.d в конце), /etc/sudoers.d 0750 root с файлом 00_<user> 0440 «<user> ALL=(ALL) ALL» (как пишет archinstall); установщик делает так же.
Реализацию делает фоновый субагент (2026-11-26), не проверено.

**How to apply:** не возвращать политику sudo в ядро. Хост-тестов нет — проверка в ВМ. Связано: [[Вход обычного пользователя]], [[Хост-тестов нет]].
