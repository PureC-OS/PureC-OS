---
тип: заметка
тема: сеть
статус: в работе
обновлено: 2026-10-28
суть: 'Wi-Fi драйвер по Linux ath9k: что готово/нет, тесты, гонки сессий'
раньше: project_ath9k_port
---
# Порт ath9k для AR9285

Драйвер `src/drivers/net/ath9k/` переписан по исходникам Linux (`/home/pabla/linux/drivers/net/wireless/ath/ath9k`, лицензия ISC, заголовки Atheros сохранены). Только AR9285 rev ≥1.2, 2.4 ГГц, HT20, polling без IRQ.

**Why:** старый драйвер выдумывал регистры/дескрипторы (SREV разбирался неверно, `AR_MAC_SLEEP 0x1F00` не существует), на железе ничего не передавал.

**How to apply:**
- `include/ath9k_regs.h` и `ath9k_initvals.h` генерируются `mk/gen_ath9k.py` из Linux-дерева — не править руками.
- Ядро: `ath9k_hw.c` (power/reset/PLL/ini/калибровка/RX-TX кольца), `ath9k_eeprom.c` (4K EEPROM, TX power). Обвязка: `ar9285.c` (скан каналов 1–11, MLME, data-путь). 802.11 data↔Ethernet: `src/net/802.11/data.c`.
- Хост-тесты `ath9k_test.c` (эмулятор регистров через `ath9k_test_read_hook/write_hook`) и `dot11_data_test.c` проходили; радио на железе НЕ проверялось.
- Не сделано: WPA2/CCMP (только open), spur mitigation, периодические калибровки/ANI, rate control (data на 11M CCK), прерывания.
- Диагностика на железе: klog строки `ar9285:` и `ath9k:` (SREV, EEPROM ver, tx_ok/tx_fail при таймауте assoc).
- В репозитории одновременно работают другие сессии Claude и делают авто-коммиты/git-операции: 2026-10-28 папка `tests/` пропала из рабочего дерева (в HEAD есть), правки откатывались — править и проверять атомарно.
