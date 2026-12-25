---
тип: заметка
тема: порты
статус: в работе
обновлено: 2026-12-25
суть: '2026-12-25: std 1.100.1 для target_os=purec РАБОТАЕТ в ВМ (16/16); дальше динамика (.eh_frame в PIE-скрипте) и rustc внутри ОС'
раньше: project_rust_port
---
# Порт Rust

2026-12-25 пользователь: «портировать будем [Rust] и стандартную библиотеку тоже».

Решения: честная ОС `target_os = "purec"` (не прикидываться Linux: раскладки stat/sigaction/pthread свои), std кроссом хостовым rustc той же версии, JSON-спека таргета, self-contained линковка (crt0.o и .a в sysroot), LLVM libunwind из cxx-stage.

Статус 2026-12-25: `make -C mk/rust test` проходит, sysroot в bin/rust-sysroot, тест bin/programs/rust/stdtest. В ВМ PureC-OS-Dev 16/16 (2026-12-25 14:16, новое ядро), overflow ловится. По пути починен баг ядра: tcp bind порт 0 и потеря адреса.

Грабли: cargo не видит правок в vendored-крейтах (штамп libc.stamp в build-std.sh); у новой версии cargo нет deps/, rlib берём из --message-format=json; имя таргета = имя файла спеки. После правок в rust/ перегенерировать purec.patch: rust/ в .gitignore, иначе правки пропадут.

**How to apply:** следующий шаг: динамика (.eh_frame в PIE-скрипте, libunwind.so, libc++.so), потом rustc внутри ОС. Для него: таргет встроенный в rustc_target, LLVM из [[Порт LLVM 23.1.8]] (собран БЕЗ потоков), proc-макросам нужен dlopen .so (std пока только статика), /proc/self/exe в procfs.

Динамика: пользователь 2026-12-25 спросил, почему порты статические. Факт: 124 статических программы (334 МБ) против 4 динамических в bin/programs; libc++/libc++abi/libunwind только .a, а linker-userspace-pie-interp.ld выкидывает .eh_frame, поэтому C++-исключения и паники Rust в динамических программах работать не будут, пока это не исправить.
