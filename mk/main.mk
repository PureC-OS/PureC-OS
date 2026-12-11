ROOT_DIR := $(CURDIR)
ARCH ?= x86_64
include $(ROOT_DIR)/src/arch/$(ARCH)/arch.mk
override BIN_DIR    := $(ROOT_DIR)/bin
KERNEL_DIR          := $(BIN_DIR)/kernel
PROGRAM_DIR         := $(BIN_DIR)/programs
ISO_ROOT            := $(BIN_DIR)/iso_root
ISO_IMAGE           := $(BIN_DIR)/purec_limine.iso
LIMINE_CONFIG       := $(BIN_DIR)/staged/limine.conf

LIBC_DIR            := $(ROOT_DIR)/programs/PureC-OS-Core-Programs/libc
CRYPT_DIR           := $(ROOT_DIR)/libxcrypt
WOLFSSL_DIR         := $(ROOT_DIR)/wolfssl
TCC_DIR             := $(ROOT_DIR)/tcc
ACPI_DIR            := $(ROOT_DIR)/acpi

export ROOT_DIR BIN_DIR

.DEFAULT_GOAL := all
.PHONY: core-stage ports test-tz qt-apps qt-core-test cmake-test all libraries programs kernel io iso wolf clean help sdl2 doomgeneric chocolate-doom gnumake userspace \
	test test-cpu test-scheduler-cpu test-scheduler-balance test-scheduler-rq test-oom test-pmm-smp test-pmm-refcount test-string test-program-alias test-path test-vfs-mount test-devfs test-format test-procfs test-sysfs test-ext2-append test-ext2-meta test-tmpfs test-vfs-perm test-blit test-hid-keymap test-console-vt test-tty test-scanf test-libm test-civil test-tz test-install-accounts test-accounts test-hdrbg test-vfs-alias test-tcp \
	test-initramfs test-dot11 test-devman test-ksym test-qr-encode test-qr-decode test-qemu-network test-qemu-network-e1000 \
	test-qemu-network-8254xgc test-qemu-network-pcnet test-box test-malloc test-fenv test-vma test-qemu-toolchain

HOST_CC ?= cc
HOST_TEST_FLAGS := -std=c11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src

test: test-cpu test-scheduler-cpu test-scheduler-balance test-scheduler-rq test-oom test-pmm-smp test-string test-program-alias test-path test-vfs-mount test-devfs test-format test-procfs test-sysfs test-ext2-append test-tmpfs test-vfs-alias test-tcp test-hid-keymap test-console-vt test-tty test-scanf test-dot11 test-initramfs test-devman test-ipc test-ksym test-qr-encode test-wolfcrypt test-box test-accounts test-blit test-civil test-ext2-meta test-hdrbg test-install-accounts test-libm test-pmm-refcount test-vfs-perm test-malloc test-fenv
	@echo "All host tests passed"

SYSCALL_TBL := $(ROOT_DIR)/src/arch/$(ARCH)/entry/syscalls/syscall_64.tbl

syscalls:
	python3 mk/syscalltbl.py $(SYSCALL_TBL) \
		--nr src/kernel/syscall/syscall_nr.h \
		--nr $(LIBC_DIR)/include/purec/abi/syscall_nr.h \
		--proto src/kernel/syscall/syscall_table.h \
		--table src/arch/$(ARCH)/entry/syscall_table.c

check-abi: syscalls
	@sh mk/check-abi.sh

.PHONY: check-abi syscalls

test-malloc:
	@mkdir -p $(BIN_DIR)/tests
	cc -std=gnu11 -O1 -Wall -Wextra -g -ffreestanding -fno-builtin \
		-Dmalloc=pc_malloc -Dfree=pc_free -Dcalloc=pc_calloc -Drealloc=pc_realloc \
		-Daligned_alloc=pc_aligned_alloc -Dposix_memalign=pc_posix_memalign \
		-Dmemalign=pc_memalign -Dmalloc_usable_size=pc_malloc_usable_size -Derrno=pc_errno \
		-c $(LIBC_DIR)/malloc.c -o $(BIN_DIR)/tests/malloc_impl.o
	cc -std=gnu11 -O1 -Wall -Wextra -g -fsanitize=address,undefined tests/malloc_test.c \
		$(BIN_DIR)/tests/malloc_impl.o -o $(BIN_DIR)/tests/malloc_test
	$(BIN_DIR)/tests/malloc_test

test-vma:
	@mkdir -p $(BIN_DIR)/tests
	cc -std=gnu11 -O1 -Wall -Wextra -g -fsanitize=address,undefined -DPUREC_HOST_TEST -I$(ROOT_DIR)/src \
		tests/vma_test.c src/kernel/process/vma.c -o $(BIN_DIR)/tests/vma_test
	$(BIN_DIR)/tests/vma_test

cmake-test:
	cmake -G Ninja -S tests/cmake -B $(BIN_DIR)/cmake-test \
		-DCMAKE_TOOLCHAIN_FILE=$(ROOT_DIR)/mk/sysroot/toolchain.cmake
	cmake --build $(BIN_DIR)/cmake-test
	@mkdir -p $(BIN_DIR)/programs
	cp $(BIN_DIR)/cmake-test/ctest $(BIN_DIR)/programs/cmaketest

test-fenv:
	@mkdir -p $(BIN_DIR)/tests
	cc -std=gnu11 -O0 -Wall -Wextra -g -ffreestanding -fno-builtin \
		-Dfeclearexcept=pc_feclearexcept -Dfetestexcept=pc_fetestexcept -Dferaiseexcept=pc_feraiseexcept \
		-Dfegetround=pc_fegetround -Dfesetround=pc_fesetround -Dfegetenv=pc_fegetenv \
		-Dfesetenv=pc_fesetenv -Dfeholdexcept=pc_feholdexcept -Dfeupdateenv=pc_feupdateenv \
		-Dfegetexceptflag=pc_fegetexceptflag -Dfesetexceptflag=pc_fesetexceptflag \
		-c $(LIBC_DIR)/fenv.c -o $(BIN_DIR)/tests/fenv_impl.o
	cc -std=gnu11 -O0 -Wall -Wextra -g tests/fenv_test.c $(BIN_DIR)/tests/fenv_impl.o -o $(BIN_DIR)/tests/fenv_test
	$(BIN_DIR)/tests/fenv_test

test-box:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -D_GNU_SOURCE -fsanitize=address,undefined \
		programs/PureC-OS-Core-Programs/box/main.c -o $(BIN_DIR)/tests/box
	sh tests/box_test.sh $(BIN_DIR)/tests/box

test-wolfcrypt:
	@test -f "$(WOLFSSL_DIR)/wolfcrypt/src/aes.c" || \
	  { echo "ERROR: wolfssl/ not found. Run: ./purec.py setup"; exit 1; }
	$(MAKE) -C $(WOLFSSL_DIR) HOST_CC="$(HOST_CC)" check-crypt

test-ipc:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST \
		tests/ipc_mailbox_test.c -o $(BIN_DIR)/tests/ipc_mailbox_test
	$(BIN_DIR)/tests/ipc_mailbox_test

test-tcp:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST \
		tests/tcp_test.c src/net/transport/tcp.c -o $(BIN_DIR)/tests/tcp_test
	$(BIN_DIR)/tests/tcp_test

test-initramfs:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) tests/initramfs_boot_test.c src/fs/initramfs/initramfs.c \
		-o $(BIN_DIR)/tests/initramfs_boot_test
	$(BIN_DIR)/tests/initramfs_boot_test

test-cpu:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/cpu_topology_test.c src/kernel/smp/cpu.c -o $(BIN_DIR)/tests/cpu_topology_test
	$(BIN_DIR)/tests/cpu_topology_test

test-scheduler-cpu:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST -pthread -ffunction-sections -fdata-sections \
		tests/scheduler_cpu_test.c src/mm/oom/oom_slab.c -Wl,--gc-sections -o $(BIN_DIR)/tests/scheduler_cpu_test
	$(BIN_DIR)/tests/scheduler_cpu_test

test-scheduler-rq:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST -pthread -ffunction-sections -fdata-sections \
		tests/scheduler_rq_test.c src/mm/oom/oom_slab.c -Wl,--gc-sections -o $(BIN_DIR)/tests/scheduler_rq_test
	$(BIN_DIR)/tests/scheduler_rq_test

test-scheduler-balance:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST -pthread -ffunction-sections -fdata-sections \
		tests/scheduler_balance_test.c src/mm/oom/oom_slab.c -Wl,--gc-sections -o $(BIN_DIR)/tests/scheduler_balance_test
	$(BIN_DIR)/tests/scheduler_balance_test

test-oom:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST \
		tests/oom_policy_test.c src/mm/oom/oom.c src/mm/oom/oom_account.c -o $(BIN_DIR)/tests/oom_policy_test
	$(BIN_DIR)/tests/oom_policy_test

test-pmm-refcount:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST \
		tests/pmm_refcount_test.c src/mm/pmm.c -o $(BIN_DIR)/tests/pmm_refcount_test
	$(BIN_DIR)/tests/pmm_refcount_test

test-pmm-smp:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST -pthread \
		tests/pmm_smp_test.c src/mm/pmm.c -o $(BIN_DIR)/tests/pmm_smp_test
	$(BIN_DIR)/tests/pmm_smp_test

test-string:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -fno-builtin \
		tests/kernel_string_test.c src/lib/string.c -o $(BIN_DIR)/tests/kernel_string_test
	$(BIN_DIR)/tests/kernel_string_test

test-program-alias:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -fno-builtin \
		tests/program_alias_test.c src/kernel/process/program_alias.c src/lib/string.c \
		-o $(BIN_DIR)/tests/program_alias_test
	$(BIN_DIR)/tests/program_alias_test

test-path:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/path_test.c programs/PureC-OS-Core-Programs/system/path.c \
		-o $(BIN_DIR)/tests/path_test
	$(BIN_DIR)/tests/path_test

test-vfs-mount:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/vfs_mount_test.c src/fs/vfs/vfs_path.c src/fs/vfs/vfs_mount.c \
		-o $(BIN_DIR)/tests/vfs_mount_test
	$(BIN_DIR)/tests/vfs_mount_test

test-devfs:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src -I$(ROOT_DIR)/src/lib \
		tests/devfs_test.c src/fs/devfs/devfs.c -o $(BIN_DIR)/tests/devfs_test
	$(BIN_DIR)/tests/devfs_test

test-format:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/format_test.c src/lib/format.c -o $(BIN_DIR)/tests/format_test
	$(BIN_DIR)/tests/format_test

test-ext2-append:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src \
		tests/ext2_append_test.c src/fs/ext/ext2/block.c src/fs/ext/ext2/dir.c \
		src/fs/ext/ext2/ext2.c src/fs/ext/ext2/file.c src/fs/ext/ext2/format.c \
		src/fs/ext/ext2/inode.c src/fs/ext/ext2/super.c src/fs/ext/ext2/debug.c \
		src/fs/ext/ext2/meta.c \
		-o $(BIN_DIR)/tests/ext2_append_test
	$(BIN_DIR)/tests/ext2_append_test

test-ext2-meta:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src \
		tests/ext2_meta_test.c src/fs/ext/ext2/block.c src/fs/ext/ext2/dir.c \
		src/fs/ext/ext2/ext2.c src/fs/ext/ext2/file.c src/fs/ext/ext2/format.c \
		src/fs/ext/ext2/inode.c src/fs/ext/ext2/super.c src/fs/ext/ext2/debug.c \
		src/fs/ext/ext2/meta.c \
		-o $(BIN_DIR)/tests/ext2_meta_test
	$(BIN_DIR)/tests/ext2_meta_test

test-sysfs:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src \
		tests/sysfs_test.c src/fs/sysfs/sysfs.c src/lib/format.c \
		-o $(BIN_DIR)/tests/sysfs_test
	$(BIN_DIR)/tests/sysfs_test

test-procfs:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src \
		tests/procfs_test.c src/fs/procfs/procfs.c src/lib/format.c \
		-o $(BIN_DIR)/tests/procfs_test
	$(BIN_DIR)/tests/procfs_test

test-tmpfs:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -I$(ROOT_DIR)/src \
		tests/tmpfs_test.c src/fs/tmpfs/tmpfs.c -o $(BIN_DIR)/tests/tmpfs_test
	$(BIN_DIR)/tests/tmpfs_test

test-vfs-perm:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) tests/vfs_perm_test.c src/fs/vfs/vfs_perm.c \
		-o $(BIN_DIR)/tests/vfs_perm_test
	$(BIN_DIR)/tests/vfs_perm_test



test-blit:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src -I$(ROOT_DIR)/src/lib tests/blit_test.c \
		src/gfx/blit.c -o $(BIN_DIR)/tests/blit_test
	$(BIN_DIR)/tests/blit_test

test-hid-keymap:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src tests/hid_keymap_test.c \
		src/drivers/input/hid_keymap.c -o $(BIN_DIR)/tests/hid_keymap_test
	$(BIN_DIR)/tests/hid_keymap_test

test-console-vt:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src tests/console_vt_test.c \
		src/drivers/display/console_vt.c -o $(BIN_DIR)/tests/console_vt_test
	$(BIN_DIR)/tests/console_vt_test

test-tty:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -DPUREC_HOST_TEST \
		tests/tty_test.c -o $(BIN_DIR)/tests/tty_test
	$(BIN_DIR)/tests/tty_test

test-scanf:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g -Dsscanf=pc_sscanf -Dvsscanf=pc_vsscanf -Dfscanf=pc_fscanf -Dvfscanf=pc_vfscanf -c $(LIBC_DIR)/scanf.c -o $(BIN_DIR)/tests/scanf_pc.o
	$(HOST_CC) -std=gnu11 -Wall -Wextra -g tests/scanf_test.c $(BIN_DIR)/tests/scanf_pc.o -o $(BIN_DIR)/tests/scanf_test
	$(BIN_DIR)/tests/scanf_test

test-libm:
	@mkdir -p $(BIN_DIR)/tests
	cc -std=gnu11 -O1 -Wall -Wextra -ffreestanding -fno-builtin -include tests/libm_rename.h -c $(LIBC_DIR)/math.c -o $(BIN_DIR)/tests/libm_math.o
	cc -std=gnu11 -O1 -Wall -Wextra -ffreestanding -fno-builtin -include tests/libm_rename.h -c $(LIBC_DIR)/libm.c -o $(BIN_DIR)/tests/libm_libm.o
	cc -std=gnu11 -O1 -Wall -Wextra -c tests/libm_test.c -o $(BIN_DIR)/tests/libm_test.o
	cc $(BIN_DIR)/tests/libm_test.o $(BIN_DIR)/tests/libm_math.o $(BIN_DIR)/tests/libm_libm.o -lm -o $(BIN_DIR)/tests/libm_test
	$(BIN_DIR)/tests/libm_test

test-tz:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src tests/tz_test.c \
		src/kernel/time/tz.c src/kernel/time/civil.c -o $(BIN_DIR)/tests/tz_test
	$(BIN_DIR)/tests/tz_test

test-civil:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -g -I$(ROOT_DIR)/src tests/civil_test.c \
		src/kernel/time/civil.c src/kernel/time/rtc.c -o $(BIN_DIR)/tests/civil_test
	$(BIN_DIR)/tests/civil_test

test-install-accounts:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) tests/install_accounts_test.c src/kernel/install/install_accounts.c \
		src/fs/vfs/vfs_perm.c -o $(BIN_DIR)/tests/install_accounts_test
	$(BIN_DIR)/tests/install_accounts_test

test-accounts:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -I$(ROOT_DIR)/libxcrypt/include tests/accounts_test.c \
		programs/PureC-OS-Core-Programs/accounts/accounts_core.c src/kernel/install/install_accounts.c \
		libxcrypt/src/sha512.c libxcrypt/src/crypt_sha512.c -o $(BIN_DIR)/tests/accounts_test
	$(BIN_DIR)/tests/accounts_test

test-hdrbg:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -I$(ROOT_DIR)/libxcrypt/include tests/hdrbg_test.c \
		src/drivers/random/random_core.c libxcrypt/src/sha512.c -o $(BIN_DIR)/tests/hdrbg_test
	$(BIN_DIR)/tests/hdrbg_test

test-vfs-alias:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/vfs_alias_test.c src/fs/vfs/vfs_alias.c src/fs/vfs/vfs_path.c \
		-o $(BIN_DIR)/tests/vfs_alias_test
	$(BIN_DIR)/tests/vfs_alias_test

test-dot11:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/dot11_assoc_test.c src/net/802.11/assoc.c -o $(BIN_DIR)/tests/dot11_assoc_test
	$(BIN_DIR)/tests/dot11_assoc_test
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/dot11_b_test.c src/net/802.11/b/b_rates.c src/net/802.11/b/b_chan.c \
		src/net/802.11/b/b_plcp.c src/net/802.11/b/b_mgmt.c -o $(BIN_DIR)/tests/dot11_b_test
	$(BIN_DIR)/tests/dot11_b_test

test-devman:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) \
		tests/devman_match_test.c -o $(BIN_DIR)/tests/devman_match_test
	$(BIN_DIR)/tests/devman_match_test

test-ksym:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -I$(ROOT_DIR)/src/kernel/diagnostics \
		tests/ksym_resolve_test.c src/kernel/diagnostics/ksym.c \
		-o $(BIN_DIR)/tests/ksym_resolve_test
	$(BIN_DIR)/tests/ksym_resolve_test

test-qr-encode:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -I$(ROOT_DIR)/src/kernel/diagnostics \
		tests/qr_encode_test.c src/kernel/diagnostics/qr.c \
		-o $(BIN_DIR)/tests/qr_encode_test
	$(BIN_DIR)/tests/qr_encode_test

test-qr-decode:
	@mkdir -p $(BIN_DIR)/tests
	$(HOST_CC) $(HOST_TEST_FLAGS) -I$(ROOT_DIR)/src \
		tests/qr_dump.c src/kernel/diagnostics/qr.c \
		-o $(BIN_DIR)/tests/qr_dump
	python3 tests/qr_decode_test.py --tool $(BIN_DIR)/tests/qr_dump $(QR_DECODE_ARGS)

test-qemu-network: test-qemu-network-e1000 test-qemu-network-8254xgc test-qemu-network-pcnet
	@echo "All QEMU wired-network tests passed"

test-qemu-network-e1000:
	@test -f "$(ISO_IMAGE)" || { echo "Missing $(ISO_IMAGE); run: make iso"; exit 1; }
	python3 tests/qemu_network.py --iso "$(ISO_IMAGE)" --driver e1000

test-qemu-network-8254xgc:
	@test -f "$(ISO_IMAGE)" || { echo "Missing $(ISO_IMAGE); run: make iso"; exit 1; }
	python3 tests/qemu_network.py --iso "$(ISO_IMAGE)" --driver 8254xgc

test-qemu-network-pcnet:
	@test -f "$(ISO_IMAGE)" || { echo "Missing $(ISO_IMAGE); run: make iso"; exit 1; }
	python3 tests/qemu_network.py --iso "$(ISO_IMAGE)" --driver pcnet

test-qemu-panic:
	@test -f "$(ISO_IMAGE)" || { echo "Missing $(ISO_IMAGE); run: make iso"; exit 1; }
	python3 tests/qemu_panic_test.py --iso "$(ISO_IMAGE)" \
		--log "$(BIN_DIR)/tests/qemu-panic.log" \
		--shot "$(BIN_DIR)/tests/qemu-panic-shot.ppm"

test-qemu-toolchain:
	@test -f "$(ISO_IMAGE)" || { echo "Missing $(ISO_IMAGE); run: make iso"; exit 1; }
	python3 tests/qemu_toolchain_test.py --iso "$(ISO_IMAGE)" \
		--log "$(BIN_DIR)/tests/qemu-toolchain.log"

all: iso

libraries:
	$(MAKE) -C $(LIBC_DIR)
	$(MAKE) -C src/libfs
	$(MAKE) -C src/libaudio

programs: libraries
	$(MAKE) -C programs/PureC-OS-Core-Programs
	@if test -f programs/purec-os-pkg/Makefile; then $(MAKE) -C programs/purec-os-pkg package; else echo "programs/purec-os-pkg not found: the image will have no pkg"; fi
	$(MAKE) -C mk/netsurf curl

ports: libraries
	$(MAKE) -C programs/PureC-OS-Core-Programs ports
	$(MAKE) -C programs/PureC-OS-Core-Programs/micropython
	@if test -f git/Makefile; then $(MAKE) -C mk/git; else echo "git/ not found, skipping git port"; fi
	@if test -f openssl/Configure; then $(MAKE) -C mk/openssl; else echo "openssl/ not found, run mk/openssl/fetch.sh"; fi
	@if test -f nasm/configure; then $(MAKE) -C mk/nasm; else echo "nasm/ not found, run mk/nasm/fetch.sh"; fi
	@if test -f binutils/configure; then $(MAKE) -C mk/binutils; else echo "binutils/ not found, run mk/binutils/fetch.sh"; fi
	@if test -f gcc/configure; then $(MAKE) -C mk/gcc; else echo "gcc/ not found, run mk/gcc/fetch.sh"; fi
	$(MAKE) -C src/make

sdl2: libraries
	$(MAKE) -C src/libsdl2

doomgeneric: libraries
	$(MAKE) -C src/doom

chocolate-doom: sdl2
	$(MAKE) -C src/chocolate

gnumake: libraries
	$(MAKE) -C src/make

userspace:
	@command -v cargo >/dev/null || { echo "cargo not found, skipping Rust userspace"; exit 0; }
	$(MAKE) -C userspace ROOT_DIR=$(ROOT_DIR) BIN_DIR=$(BIN_DIR)



wolf: $(WOLFSSL_DIR)/wolfcrypt/src/aes.c
	$(MAKE) -C $(WOLFSSL_DIR) module
	$(MAKE) -C $(WOLFSSL_DIR) lib


io:
	$(MAKE) -C src/io

kernel:
	@test -f "$(CRYPT_DIR)/src/sha512.c" || \
	  { echo "ERROR: libxcrypt/ not found. Run: ./purec.py setup"; exit 1; }
	@test -f "$(ACPI_DIR)/src/acpi.c" || \
	  { echo "ERROR: acpi/ not found. Run: ./purec.py setup"; exit 1; }
	$(MAKE) -C src/io
	$(MAKE) -C src/kernel
	$(MAKE) -C src/fs/ext
	$(MAKE) -C src/fs/fat module
	$(MAKE) -C src/io/storage module
	$(MAKE) -C src/drivers/usb module
	$(MAKE) -C src/drivers/net/e1000    module
	$(MAKE) -C src/drivers/net/82543gc  module
	$(MAKE) -C src/drivers/net/pcnet    module
	$(MAKE) -C src/drivers/net/ath9k    module
	$(MAKE) -C $(CRYPT_DIR)             module
	$(MAKE) -C $(CRYPT_DIR)             BIN_DIR=$(BIN_DIR)
	@mkdir -p $(BIN_DIR)/lib
	cp $(CRYPT_DIR)/build/libpurecrypt.a $(BIN_DIR)/lib/libpurecrypt.a
	$(MAKE) -C $(ACPI_DIR)              module
	$(MAKE) -C src/drivers/random       module

core-stage: programs
	$(MAKE) -C programs/PureC-OS-Core-Programs packages
	$(MAKE) -C programs/purec-os-pkg host
	sh mk/pkg/stage.sh "$(ROOT_DIR)" "$(BIN_DIR)/core-repo" "$(BIN_DIR)/stage" "$(ROOT_DIR)/programs/purec-os-pkg/build/host/pkg"

ISO_KERNEL_VERSION := $(shell sed -n 's/^KERNEL_VERSION=//p' $(ROOT_DIR)/src/kernel/kconfig)

iso: kernel programs core-stage
	@set -eu; \
	limine_share=""; \
	for candidate in /usr/share/limine /tmp/limine-pkg/usr/share/limine; do \
		if [ -f "$$candidate/limine-bios-cd.bin" ]; then limine_share="$$candidate"; break; fi; \
	done; \
	limine_bin=""; \
	for candidate in /usr/bin/limine /tmp/limine-pkg/usr/bin/limine; do \
		if [ -x "$$candidate" ]; then limine_bin="$$candidate"; break; fi; \
	done; \
	if [ -z "$$limine_share" ] || [ -z "$$limine_bin" ]; then \
		echo "ERROR: Limine not found in /usr or /tmp/limine-pkg" >&2; exit 1; \
	fi; \
	rm -rf "$(ISO_ROOT)"; \
	mkdir -p "$(ISO_ROOT)/boot/limine" "$(ISO_ROOT)/EFI/BOOT" \
		"$(ISO_ROOT)/bin/program" "$(ISO_ROOT)/lib/modules/$(ISO_KERNEL_VERSION)" \
		"$(ISO_ROOT)/lib/firmware"; \
	command -v python3 >/dev/null || { echo "python3 required (mk/gen_assets.py)" >&2; exit 1; }; \
	python3 "$(ROOT_DIR)/mk/gen_assets.py" --root "$(ROOT_DIR)" --iso "$(ISO_ROOT)" --staged "$(BIN_DIR)/staged" --modules "$(BIN_DIR)/modules" --stage "$(BIN_DIR)/stage"; \
	cp "$(KERNEL_DIR)/kernel-limine.elf"    "$(ISO_ROOT)/boot/kernel.elf"; \
	cp "$(KERNEL_DIR)/kernel-fallback.elf"  "$(ISO_ROOT)/boot/kernel-fallback.elf"; \
	[ -f "$(KERNEL_DIR)/kernel.map" ] && cp "$(KERNEL_DIR)/kernel.map" "$(ISO_ROOT)/boot/kernel.map" || true; \
	for mod in ext2 crypt acpi random e1000 e1000_82543gc pcnet_am79c970a ar9285; do \
		for ext in elf ko; do \
			f="$(BIN_DIR)/modules/$$mod.$$ext"; \
			[ -f "$$f" ] && cp "$$f" "$(ISO_ROOT)/lib/modules/$$mod.$$ext" || true; \
		done; \
	done; \
	for f in "$(BIN_DIR)"/modules/*.so; do \
		[ -f "$$f" ] && cp "$$f" "$(ISO_ROOT)/lib/modules/$(ISO_KERNEL_VERSION)/" || true; \
	done; \
	cp "$$limine_share/$(ARCH_EFI_NAME)"              "$(ISO_ROOT)/EFI/BOOT/$(ARCH_EFI_NAME)"; \
	sh "$(ROOT_DIR)/mk/make_esp_image.sh" "$(ISO_ROOT)" "$(ISO_ROOT)/boot/esp.img"; \
	cp "$(LIMINE_CONFIG)"                        "$(ISO_ROOT)/boot/limine/limine.conf"; \
	cp "$(LIMINE_CONFIG)"                        "$(ISO_ROOT)/limine.conf"; \
	cp "$$limine_share/limine-bios.sys"          "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/limine-bios-cd.bin"       "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/limine-uefi-cd.bin"       "$(ISO_ROOT)/boot/limine/"; \
	cp "$$limine_share/$(ARCH_EFI_NAME)"              "$(ISO_ROOT)/EFI/BOOT/$(ARCH_EFI_NAME)"; \
	[ -f "$$limine_share/BOOTIA32.EFI" ] && cp "$$limine_share/BOOTIA32.EFI" "$(ISO_ROOT)/EFI/BOOT/" || true; \
	xorriso -as mkisofs \
		-b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
		--protective-msdos-label "$(ISO_ROOT)" -o "$(ISO_IMAGE)"; \
	"$$limine_bin" bios-install "$(ISO_IMAGE)"; \
	echo "ISO created: $(ISO_IMAGE)"

clean:
	$(MAKE) -C src/kernel      clean 2>/dev/null || true
	$(MAKE) -C $(LIBC_DIR)        clean 2>/dev/null || true
	$(MAKE) -C src/libfs       clean 2>/dev/null || true
	$(MAKE) -C src/libaudio    clean 2>/dev/null || true
	$(MAKE) -C src/libsdl2     clean 2>/dev/null || true
	$(MAKE) -C src/doom        clean 2>/dev/null || true
	$(MAKE) -C src/chocolate   clean 2>/dev/null || true
	$(MAKE) -C src/make        clean 2>/dev/null || true
	$(MAKE) -C src/libsdl2_mixer clean 2>/dev/null || true
	$(MAKE) -C programs/PureC-OS-Core-Programs clean 2>/dev/null || true
	$(MAKE) -C src/io          clean 2>/dev/null || true
	$(MAKE) -C src/fs/ext      clean 2>/dev/null || true
	$(MAKE) -C src/fs/fat      clean 2>/dev/null || true
	$(MAKE) -C src/io/storage  clean 2>/dev/null || true
	$(MAKE) -C src/drivers/usb clean 2>/dev/null || true
	$(MAKE) -C $(WOLFSSL_DIR)  clean 2>/dev/null || true
	rm -rf $(BIN_DIR)/iso_root $(BIN_DIR)/staged $(BIN_DIR)/stage $(BIN_DIR)/core-repo
	@echo "Clean done."

help:
	@echo ""
	@echo "  ./purec.py          — interactive TUI (recommended)"
	@echo ""
	@echo "  make                build kernel + programs + ISO"
	@echo "  make kernel         build kernel only"
	@echo "  make libraries      build libraries"
	@echo "  make programs       build Ring-3 programs"
	@echo "  make wolf           build libwolf.a + wolf.ko (wolfSSL port)"
	@echo "  make iso            assemble ISO image"
	@echo "  make test           run all host tests"
	@echo "  make test-cpu       run host CPU discovery tests"
	@echo "  make test-dot11     run 802.11 association tests"
	@echo "  make test-ksym       run kernel symbol resolver tests"
	@echo "  make test-qr-encode  run QR encoder unit tests"
	@echo "  make test-qr-decode  run QR encode/decode round-trip test"
	@echo "  make test-qemu-network  test each wired NIC in a separate QEMU VM"
	@echo "  make clean          remove build artefacts"
	@echo ""
	@echo "  NOTE: external repos must be fetched first:"
	@echo "        ./purec.py setup"
	@echo ""

qt-core-test:
	cmake -G Ninja -S tests/qt-core -B $(BIN_DIR)/qt-core-test \
		-DCMAKE_TOOLCHAIN_FILE=$(ROOT_DIR)/mk/sysroot/toolchain.cmake \
		-DQT_HOST_PATH=/usr -DQT_HOST_PATH_CMAKE_DIR=/usr/lib/cmake
	cmake --build $(BIN_DIR)/qt-core-test
	@mkdir -p $(BIN_DIR)/programs
	cp $(BIN_DIR)/qt-core-test/qtcoretest $(BIN_DIR)/programs/qtcoretest

qt-apps:
	cmake -G Ninja -S qt-apps -B $(BIN_DIR)/qt-apps \
		-DCMAKE_TOOLCHAIN_FILE=$(ROOT_DIR)/mk/sysroot/toolchain.cmake \
		-DQT_HOST_PATH=/usr -DQT_HOST_PATH_CMAKE_DIR=/usr/lib/cmake
	cmake --build $(BIN_DIR)/qt-apps
	@mkdir -p $(BIN_DIR)/programs
	cp $(BIN_DIR)/qt-apps/terminal/qt-terminal $(BIN_DIR)/programs/qt-terminal
PKG_SIGN_KEY ?= $(HOME)/.config/purec-pkg/signing.pem

.PHONY: repo
repo: programs
	python3 $(ROOT_DIR)/mk/pkg/ports.py $(BIN_DIR)/repo $(if $(wildcard $(PKG_SIGN_KEY)),--sign $(PKG_SIGN_KEY),)
