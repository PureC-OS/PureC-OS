---
тип: заметка
тема: планы
статус: справка
обновлено: 2026-11-13
суть: 'съёмка ВМ (VBoxManage recording, ydotool), монтаж ТОЛЬКО через filmcraft-cli, сцены, грабли'
раньше: project_promo_video
---
# Промо-ролик PureC OS

Пользователь (2026-11-13) делает промо-ролик PureC OS: без титров и музыки (пока), снимать ВЕСЬ рабочий стол 1920x1080, без зума на окно. Ребут ВМ и движение курсора разрешены. В госте пользователь `test`, пароль и sudo-пароль `0000` (хостовый sudo другой, не трогать). Сцена 1 (10-15 с): терминал: `man sudo` (пробел, q), `sudo whoami`, `ls`, `uname -a`, `free`, `ps`. Готовый v1: ~/.cache/purec-vm/promo_scene1_filmcraft.mp4. Сцена 2 предложена: Settings/About, HTOP, 2048, перетаскивание и ресайз окон, разворот; ждёт согласия.

**Съёмка:** `VBoxManage controlvm "PureC OS-64" recording videores 1920 1080` (ширина и высота ОТДЕЛЬНЫМИ аргументами), `recording videofps 30`, `recording videorate 12000`, `recording filename /путь/имя` (файл получит суффикс `-screen0.webm`), `recording start|stop`. После перезапуска ВМ настройки СБРАСЫВАЮТСЯ на 1024x768, проверять ffprobe. Мышь: `ydotoold --socket-path=/tmp/promo/ydo.sock` + `ydotool mousemove/click 0xC0`, ход почти 1:1; позицию сверять по скриншотам (отрисовка отстаёт на шаг). Хелперы в /tmp/promo/lib.py (временные). `sudo` не кэширует пароль, каждый вызов спрашивает. В /root у test пусто.

**Монтаж (пользователь хочет именно Filmcraft, не ffmpeg):** Flatpak ai.storyteller.filmcraft, `flatpak run --command=filmcraft-cli ai.storyteller.filmcraft ...`. Flatpak НЕ видит /tmp, файлы только в $HOME (рабочая папка ~/.cache/purec-vm/promo, проект promo.fcproj). Приложение без --control, поэтому headless: `--project p.fcproj --save run script.jsonl` (по строке {"id","params"}), `import`, `inspect`, `export out.mp4 --format h264 --quality 90 --no-audio`. Команды: file.newSequence, timeline.place (sourceIn/duration как {"seconds":..}), clip.speedDuration (speed=165), sequence.applyVideoTransition (dip_to_black, cross_dissolve; edge in/out), effects.setParam/addKeyframe для motion (зум). Список: `filmcraft-cli commands [фильтр]`. Связано: [[ВМ]], [[ВМ]].

**Why:** пользователь сам просил именно Filmcraft (сделан для агентов), ffmpeg «не так удобно».
**How to apply:** монтировать только через filmcraft-cli; перед съёмкой выставлять videores; не коммитить файлы ролика в репо.
