---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-08
суть: 'решение патчить NetSurf вместо Ladybird; дизайн libcss custom properties, план Duktape'
раньше: project_netsurf_css_js
---
# NetSurf, CSS var() + JS

Решение пользователя 2026-11-08: Ladybird пока не берём (требует Rust std для PureC, Skia, ICU, Qt GUI; недели работы). Вместо этого патчим NetSurf: (1) нормальные CSS-переменные в libcss, (2) JavaScript через Duktape. Servo/Ladybird остаются идеей на потом (оба требуют Rust std).

База: `make -C mk/netsurf browser` собирает bin/programs/netsurf (4.5 МБ) — проверено 2026-11-08 (fetch.sh теперь качает ВСЁ: buildsystem, libpng v1.6.47, libjpeg-turbo 2.1.5.1, libexpat R_2_6_4, zlib; netsurf-libs/ в .gitignore). JS отключён флагом NETSURF_USE_DUKTAPE=NO в mk/netsurf/build-netsurf.sh; в дереве netsurf уже есть duktape.c, dukky.c и 67 .bnd; нужен хостовый nsgenbind (git://git.netsurf-browser.org/nsgenbind.git, flex+bison на хосте есть).

Дизайн CSS var() в libcss (src в netsurf-libs/libcss, HEAD 2d962e6, не под нашим git, патчить скриптом mk/netsurf/patch-libcss.sh по образцу patch-libnsfb.sh): libcss считает ЧАСТИЧНЫЕ стили (наследование не разворачивается, стили дедуплицируются, у узла есть css_node_data с доступом к данным родителя), каскад идёт по возрастанию специфичности, при равенстве побеждает обработанное позже. План: (а) parseProperty (src/parse/language.c): `--имя` -> спец-опкод CUSTOM (имя+сырой текст значения в таблице строк листа), значение стандартного свойства с FUNCTION var( -> спец-опкод PENDING (id свойства + текст + important); (б) select.c: cascade_style обрабатывает спец-опкоды до prop_dispatch, custom копятся в state с учётом приоритета, pending откладываются со своим состоянием каскада; в prop_state добавить поле order и в css__outranks_existing при равной специфичности сравнивать order; (в) после листов и inline-стиля: собрать итоговую карту custom (родитель из css_node_data + свои, var() внутри значений разрешать с защитой от циклов), затем проиграть pending: подстановка текста var(--x, fallback), токенизация css__lexer, обработчик свойства -> временный css_style -> cascade_style с восстановленным контекстом; (г) карту custom хранить в css_node_data (refcount, ребёнок без своих custom делит родительскую). Проверять хостовыми тестами libcss (test/select.c, .dat).
