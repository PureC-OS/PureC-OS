---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-07
суть: 'ГОТОВО: tcc2/tcc3 собраны внутри ВМ, как повторить'
раньше: project_tcc_selfhost
---
# Самосборка TCC в ОС

Цель пользователя: собрать TCC ВНУТРИ ОС (не на хосте), исходники качать curl-ом. tcc/ в репо — форк github.com/PureC-OS/PureC-TCC (патчи TCC_TARGET_PUREC уже закоммичены, HEAD bbc0556), поэтому патчить в ОС не нужно. В ОС нет patch/tar/gzip; /include = алиас на /usr/include.

Сделано в ВМ (2026-11-07): `mkdir /work/tcc`, 21 файл (tcc.c libtcc.c tccpp.c tccgen.c tccdbg.c tccelf.c tccasm.c tccrun.c x86_64-gen.c x86_64-link.c i386-asm.c/.h x86_64-asm.h i386-tok.h tcc.h libtcc.h tcctok.h elf.h stab.h stab.def dwarf.h tcctools.c) скачаны с https://raw.githubusercontent.com/PureC-OS/PureC-TCC/main/, размеры совпали с хостом (1208412 байт); config.h — из PureC-OS/Dev/mk/tcc/config.h. Команда сборки: `tcc -DTCC_TARGET_X86_64 -DTCC_TARGET_PUREC -I/work/tcc -o /work/tcc2 /work/tcc/tcc.c`. Первая попытка упала на отсутствии stdint.h в /usr/include; stdint.h добавлен в libc/hosted и manifest (нужна пересборка ISO).

**Why:** хостовые сборки брали stdint.h у gcc, поэтому дыры не было видно.
**How to apply:** после пересборки ISO повторить компиляцию, смотреть следующие ошибки; потом libtcc1 и проверка tcc2 на hello.c. Терминал ВМ обрезает ввод ~230 символов, `ls` не принимает флаги, heredoc не работает; скрипт-обёртка отправки: keyboardputstring + scancode 1c 9c. Связано: [[Порт curl]], [[ВМ]].


ИТОГ 2026-11-07 (третья попытка): после stdint.h и include guard'ов в time.h/sys/socket.h/netinet/in.h (tcc сравнивает #pragma once по строке пути, `/include/sys/../time.h` != `/include/time.h`) сборка прошла: /work/tcc2 (467040 байт, `-v` ок), ex1.c (нужен -I/work для tcclib.h) печатает Hello World, tcc2 собрал tcc3 того же размера 467040 и он запускается. Побайтово не сравнивали (нет cmp). Не сделано: libtcc1.a и /lib/tcc/include в ОС собирались на хосте, не из скачанного; автоматизация (скрипт/Makefile для make в ОС).
