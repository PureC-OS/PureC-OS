---
тип: заметка
тема: порты
статус: готово
обновлено: 2026-11-07
суть: 'curl+wolfSSL работает в ВМ; настройки wolfSSL, грабли конфига'
раньше: project_curl_port
---
# Порт curl

curl собирается из сабмодуля curl/ (секция в src/programs/Makefile, mk/curl/curl_config.h, mk/curl/list.mk берёт списки из Makefile.inc). Проверено в ВМ: http и https (google.com) работают, DNS/TCP/TLS ок.

wolfSSL userspace (блок WOLF_PUREC_TLS в wolfssl/purec/user_settings.h) теперь с OPENSSL_EXTRA, HAVE_EX_DATA, кэшем сессий, файловой системой, встроенным сокетным IO (без WOLFSSL_USER_IO/NO_SOCK); wolf.ko не затронут. httpsget регистрирует свои колбэки и работает по-прежнему.

**Why:** первая версия падала: NO_FILESYSTEM (ошибка 35), потом CURL_CA_PATH "none" в конфиге заставил curl читать несуществующий каталог (ошибка 77, моя ошибка), потом USER_IO без колбэков (-308).

**How to apply:** в curl_config.h не определять CURL_CA_PATH и не ставить `#define X 0` для HAVE_*/USE_* (curl проверяет через #ifdef). Дальше: браузер (netsurf) использует curl как fetcher. Связано: [[Загрузчик .so и libc]].
