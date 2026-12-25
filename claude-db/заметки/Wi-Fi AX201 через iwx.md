---
тип: заметка
тема: сеть
статус: готово
обновлено: 2026-11-23
суть: 'порт OpenBSD iwx; открытая сеть и WPA2 РАБОТАЮТ на железе; WPA2 не описан в changelog'
раньше: project_iwx_ax201
---
# Wi-Fi AX201 через iwx

Решение 2026-11-11: AX201 на ноутбуке ASUS (CNVi Alder Lake-P, 00:14.3, subsys 0070, RF HR B5) портируем с OpenBSD iwx(4), не с Linux iwlwifi (тот на mac80211). Исходники и прошивка в `third_party/openbsd-iwx/` (прошивка so-a0-hr-b0-77 из linux-firmware-intel, iwx ждёт API 77, Linux грузит 89). Драйвер `src/drivers/net/iwx/` (iwx.c, iwx_compat.h включает if_iwxreg.h без правок), поток `iwx` из init.c, прошивка — модуль Limine через manifest.

Этапы: 1) alive + INIT_COMPLETE + MAC — РАБОТАЕТ на железе с первого раза (2026-11-11, ALIVE 141 мс, MAC совпал с Linux; MAC пользователя нигде не публиковать); 2) сканирование; 3) ассоциация open; 4) WPA2 — handshake из OpenBSD net80211 (ieee80211_pae_*.c, ieee80211_crypto.c), примитивы SHA1/HMAC/AES/key_wrap положить в libxcrypt (см. [[Правила]]); 5) данные + DHCP.

Этап 2 (2026-11-12) РАБОТАЕТ на железе (скан 38 каналов за 4,4 с, 15 сетей; прошивка даёт scan cmd ver 15, раскладка v14 подходит): второй запуск прошивки (run_init_mvm_ucode(sc,0)), iwx_runtime_config (команды как в OpenBSD iwx_init_hw, SOC: LTR 2500 + low-latency xtal 12000 по Linux so_long_latency), MCC "ZZ" -> карта каналов, пассивный SCAN_REQ_UMAC v17/v14, разбор beacon в таблицу BSS, работа опросом. Важно: SO-MAC (51f0) = семейство AX210 -> RX-дескриптор v3 64 байта, 1 пакет на буфер (субагент ошибочно говорил 22000). Прерывания (MSI) пока не подключены — общего MSI/IO-APIC-хелпера в ядре нет.

Этап 3 (2026-11-12) РАБОТАЕТ на железе: assoc за 73 мс, AID 1, EAPOL msg1 пришёл. Падение прошивки при teardown (REMOVE_STA при живой очереди 1) исправлено порядком mac assoc=0 -> SCD_QUEUE REMOVE -> unprotect -> rm_sta, на железе фикс не проверен. Следующий этап — 4-way handshake (PTK/GTK, ключи через ADD_STA_KEY). Детали этапа: iwx_associate (phy/mac/binding/sta/SCD queue 1/session protection, TX gen3 на очереди 1, MLME из src/net/802.11 с RSN IE), цель — assoc ok + EAPOL msg1. Выбор сети: сильнейшая WPA2-PSK/CCMP или -DIWX_ASSOC_SSID. Сеть пользователя WPA2/3 mixed на ch 6.

2026-11-12 позже: iwx — сервис (iwx_service_loop), зарегистрирован в net/wifi как wlan0 (ops scan/connect/disconnect/poll), Настройки видят сети; WPA2 connect -> ошибка -20 после EAPOL msg1. Teardown-фикс на железе ПОДТВЕРЖДЁН (mgmt queue removed, без падения). Не проверено: работа через Настройки на железе.

2026-11-12 вечер: на железе подключился к открытой точке телефона (AndroidAP, ch6), телефон видит клиента — Настройки работают через wlan0. DHCP не было (не было TX). Добавлены data TX/RX (SPSC-очереди, dot11_ethernet_to_data, 11M CCK/24M OFDM фикс), bmiss/deauth -> потеря связи, тихий лог. РАБОТАЕТ на железе (2026-11-12): DHCP, ping 8.8.8.8, curl https://google.com по открытой сети. Осталось: WPA2 4-way handshake + CCMP-ключи (ADD_STA_KEY), прерывания вместо опроса, TLC/скорости, 802.11n.

**How to apply:** тестировать только на железе (лог через debugfs, см. [[Железо тачпада и батарея]]); главный риск этапа 1 — латчится ли ALIVE в CSR_INT при CSR_INT_MASK=0 (в коде есть фолбэк).

2026-11-22: WPA2 (WPA state machine + EAPOL 4-way + ключи, 6080474/25c52d2/57d8135) РАБОТАЕТ на железе (ASUS) по словам пользователя 2026-11-23. В CHANGELOG ещё не описан.
