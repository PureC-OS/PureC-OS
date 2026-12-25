---
тип: заметка
тема: ядро
статус: готово
обновлено: 2026-11-21
суть: 'smp.c TSC_ADJUST+рукопожатие; на железе не проверено, wifi-заплатку оставить'
раньше: project_tsc_sync
---
# Синхронизация TSC

На железе (Alder Lake ASUS) cpu0 отставал от остальных ~430 мс → беззнаковый underflow в таймаутах (wifi connect «timeout 15s» через 7 мс, poll overshot by 4294966xxx). Сделано в src/arch/x86_64/smp.c: выравнивание IA32_TSC_ADJUST по BSP + рукопожатие 32 раунда, поправка если >2000 тактов, лог `tsc: cpuN offset A -> B cycles`. Заплатку elapsed_ms() в net/wifi/wifi.c пользователь велел ОСТАВИТЬ.
**How to apply:** при следующих логах с железа проверить строки `tsc:`. Связано: [[Wi-Fi AX201 через iwx]].
