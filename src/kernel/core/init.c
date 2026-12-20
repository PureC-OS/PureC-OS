#include "../../fs/vfs/vfs.h"
#include "../../fs/vfs/rootfs.h"
#include <acpi/acpi.h>
#include "../../drivers/net/iwx/iwx.h"
#include "../../io/swap.h"
#include "init.h"
#include "../../drivers/input/i2c_hid_touchpad/i2c_hid_touchpad.h"
#include "../../drivers/serial/serial.h"
#include "../../net/core/net_service.h"
#include "../../net/tests/qemu_network_test.h"
#include <arch/x86_64/boot/boot_options.h>
#include "../diagnostics/klog_disk.h"
#include "../diagnostics/boot_diag.h"
#include "../diagnostics/journal.h"
#include "../diagnostics/klog.h"
#include "../postmortem/bugcheck.h"
#include "../process/process.h"
#include "../process/scheduler.h"
#include "../smp/cpu.h"
#include "../tty/vtcon.h"

void init_process_start(void)
{
  /* Инициализация процесса инициализации 
   * тут идут инициализационные действия
   */
  boot_diag_checkpoint(BOOT_STAGE_USERSPACE_INIT, "start init process");
  klog(KLOG_OK, "Booting init process");
  scheduler_init(); /* Ну тут мы инициализируем планировщик */
  klogf(KLOG_INFO, "sched: %u CPUs online enabling parallel scheduling", cpu_online_count());

  /* Создание процесса инициализации 
   * если не удалось создать процесс, то паника ну бля просто вот так 
   */
  const char *pid1_path = "/bin/init";
  struct file_stat_info emergency_info;
  if (rootfs_failed() && vfs_stat("/sbin/emergency", &emergency_info) >= 0)
  {
    pid1_path = "/sbin/emergency";
    klogf(KLOG_ERROR, "rootfs: root filesystem unavailable (%s), starting the emergency shell",
          rootfs_status_name(rootfs_status()));
  }
  int32_t init_pid = process_spawn_module(pid1_path, "");
  if (init_pid != 1)
  {
    /* Ну вот тут как раз делаем панику 
     * Если init сдох сразу паника
     */
    klogf(KLOG_ERROR, "process: %s returned pid=%d; expected 1", pid1_path, init_pid);
    /* Ну блять тут понятно 
     * Эта хуйня сразу будет в панеке
     */
    BUGCHECK_EX(BUGCHECK_PROC_INIT_START_FAILED, (uint64_t)(int64_t)init_pid, 0, 0, 0, "%s", init_pid < 0 ? process_last_spawn_error() : "init started with an invalid PID");
  }

  /* Если все заебися то мы в klog говорим ок
   */
  klog(KLOG_OK, "process PID 1 is running");

  /* Ок ну тут инитуей консоль 
   * Ок а нахуй тут if я сам не ебу
   */
  if (!vtcon_ready())
  klog(KLOG_WARN, "vtcon: no framebuffer text console"); // но тут похуй
  vtcon_start_thread();
  boot_diag_checkpoint(BOOT_STAGE_USERSPACE_RUN, "init and consoles ready, starting scheduler");

  int32_t log_tid = scheduler_create_thread(klog_disk_thread, 0, "kernel-log", 3, -1); // ну бля тут делаем старт первых тасок
  if (log_tid >= 0)
  scheduler_set_qos(log_tid, SCHED_QOS_BACKGROUND);
  /* Запуск journal 
   * ОООООО Бля а я блять искал где он 
   * Я рил думал то что это Kernel Thread хуйня
   */
  journal_start(); 
  vfs_writeback_start(); // так ну тут vfs что имено хуй знаеть 
  (void)purec_i2c_hid_touchpad_start();
  acpi_ec_start_event_thread();

  /* Создаём ветку WiFI
   * Тут кароче если на железы эта хуйня iwx_start под intel ax201
   * вот тут мы проверяем права (net_service_thread, 0, "net-rx", 2, -1, SCHED_QOS_UTILITY, PROCESS_CAP_NET_ADMIN);
   */
  (void)iwx_start();
  int32_t net_pid = process_spawn_service(net_service_thread, 0, "net-rx", 2, -1, SCHED_QOS_UTILITY, PROCESS_CAP_NET_ADMIN);
  // вот опять нахуй тут if ну похуй
  if (net_pid < 0)
    klog(KLOG_WARN, "net: failed create service process");
  if (qemu_network_test_requested())
  {
    int t = scheduler_create_thread(qemu_network_test_thread, 0, "qemu-net-test", 3, -1);
    if (t < 0)
      klog(KLOG_ERROR, "[NETTEST] RESULT FAIL stage=thread status=-1");
    else
      scheduler_set_qos(t, SCHED_QOS_BACKGROUND);
  }
  swap_daemon_start();
  klog(KLOG_OK, "init threads created, starting scheduler");
  serial_write_string("[SCHED] start\n");
  scheduler_start();
  scheduler_idle_loop();
}
