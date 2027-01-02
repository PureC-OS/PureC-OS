#include <arch/arch.h>
#include <arch/x86_64/idt/include/idt.h>
#include <drivers/serial/serial.h>
#include <drivers/display/gop/include/fb.h>
#include <uapi/kernel/errno.h>
#include <uapi/kernel/signal.h>
#include <kernel/syscall/syscall.h>
#include <kernel/postmortem/bugcheck.h>
#include <drivers/interrupts/timer.h>
#include <kernel/process/scheduler.h>
#include <kernel/process/process.h>
#include <kernel/process/signal.h>
#include <kernel/klog.h>
#include <stdint.h>
#include <stdbool.h>
#include <mm/vmm.h>
#include <kernel/smp/smp.h>
#include <arch/x86_64/lapic.h>
#include <kernel/smp/cpu.h>
#include <arch/x86_64/gdt/include/gdt.h>
#include <arch/x86_64/boot/boot_options.h>

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr idtp;
static struct idt_entry ap_idt[CPU_MAX_COUNT][256] __attribute__((aligned(16)));
static struct idt_ptr ap_idtp[CPU_MAX_COUNT];

extern void *isr_stub_table[256];
extern void idt_load(uint64_t);

void idt_set_gate(int n, uint64_t handler, uint8_t flags) {
    idt[n].offset_low  = handler & 0xFFFF;
    idt[n].selector    = 0x08;
    idt[n].ist         = 0;
    idt[n].type_attr   = flags;
    idt[n].offset_mid  = (handler >> 16) & 0xFFFF;
    idt[n].offset_high = (handler >> 32) & 0xFFFFFFFF;
    idt[n].zero        = 0;
}

static void idt_set_ist(int n, uint8_t ist){
    idt[n].ist=ist&0x07;
}

struct isr_regs {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, err;
    uint64_t rip, cs, rflags, rsp, ss;
};

static void trap_to_pm_regs(const struct isr_regs *f, uint64_t cr2, struct pm_regs_x86_64 *r){
    arch_pm_capture_system(r);
    r->rax=f->rax; r->rbx=f->rbx; r->rcx=f->rcx; r->rdx=f->rdx;
    r->rsi=f->rsi; r->rdi=f->rdi; r->rbp=f->rbp; r->rsp=f->rsp;
    r->r8=f->r8; r->r9=f->r9; r->r10=f->r10; r->r11=f->r11;
    r->r12=f->r12; r->r13=f->r13; r->r14=f->r14; r->r15=f->r15;
    r->rip=f->rip; r->rflags=f->rflags; r->cs=f->cs; r->ss=f->ss;
    r->cr2=cr2; r->vector=f->vector; r->error_code=f->err;
}

static void deliver_timer_signals(struct isr_regs *regs, uint64_t cs){
    if((cs&3)!=3) return;
    struct process *p=process_current();
    if(!p) return;
    if(__atomic_load_n(&p->exit_group,__ATOMIC_ACQUIRE)) process_thread_checkpoint();
    if(!(p->sig_pending & ~p->sig_blocked)) return;
    scheduler_enter_kernel();
    signal_deliver((struct syscall_regs*)regs);
    (void)process_fault_finish();
    scheduler_leave_kernel();
}

static inline void pic_eoi(uint8_t irq){
    if(irq>=8) __asm__ volatile("outb %0,%1"::"a"((uint8_t)0x20),"Nd"((uint16_t)0xA0));
    __asm__ volatile("outb %0,%1"::"a"((uint8_t)0x20),"Nd"((uint16_t)0x20));
}

static inline uint8_t pic_imr_read(uint16_t port){
    uint8_t v;
    __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port));
    return v;
}

static inline void pic_imr_write(uint16_t port, uint8_t v){
    __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(port));
}

static void *irq_handler_fn[16] = {0};
static void *irq_handler_ctx[16] = {0};

static void (*vector_handler_fn[256])(void*);
static void *vector_handler_ctx[256];

void idt_set_vector_handler(uint8_t vector, void (*fn)(void*), void *ctx){
    if(vector<48) return;
    vector_handler_ctx[vector]=ctx;
    __atomic_store_n(&vector_handler_fn[vector],fn,__ATOMIC_RELEASE);
}

void idt_set_irq_handler(uint8_t irq, void *fn, void *ctx){
    if(irq>=16) return;
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli":"=r"(flags)::"memory");
    irq_handler_fn[irq]=fn;
    irq_handler_ctx[irq]=ctx;
    if(flags & (1ULL<<9)) __asm__ volatile("sti":::"memory");
}

void idt_clear_irq_handler(uint8_t irq){
    if(irq>=16) return;
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli":"=r"(flags)::"memory");
    irq_handler_fn[irq]=0;
    irq_handler_ctx[irq]=0;
    if(flags & (1ULL<<9)) __asm__ volatile("sti":::"memory");
}

void idt_unmask_irq(uint8_t irq){
    if(irq>=16) return;
    uint16_t port = irq<8 ? 0x21 : 0xA1;
    uint8_t bit = (uint8_t)(1u << (irq & 7));
    pic_imr_write(port, (uint8_t)(pic_imr_read(port) & ~bit));
}

void idt_mask_irq(uint8_t irq){
    if(irq>=16) return;
    uint16_t port = irq<8 ? 0x21 : 0xA1;
    uint8_t bit = (uint8_t)(1u << (irq & 7));
    pic_imr_write(port, (uint8_t)(pic_imr_read(port) | bit));
}
extern void ps2_mouse_handler(void);

#define IRQ_STORM_INTERVAL_MS 5000U
#define IRQ_STORM_RATE 2000U
/* Ниже исключения процессора: page fault и NMI для сброса TLB сыплются тысячами
 * в секунду, это работа, а не шторм. */
#define IRQ_FIRST_VECTOR 32U

static uint64_t vector_counts[256];

uint64_t idt_vector_count(uint8_t vector){
    return __atomic_load_n(&vector_counts[vector],__ATOMIC_RELAXED);
}

void idt_check_interrupt_rates(void){
    static uint64_t snapshot[256];
    static uint64_t last_ms;
    static bool baseline_logged;
    uint64_t now=timer_ticks();
    if(!last_ms){
        for(unsigned v=0;v<256;v++) snapshot[v]=idt_vector_count((uint8_t)v);
        last_ms=now;
        return;
    }
    uint64_t elapsed=now-last_ms;
    if(elapsed<IRQ_STORM_INTERVAL_MS) return;
    uint32_t top_vector[3]={0,0,0};
    uint64_t top_rate[3]={0,0,0};
    for(unsigned v=IRQ_FIRST_VECTOR;v<256;v++){
        uint64_t count=idt_vector_count((uint8_t)v);
        uint64_t rate=(count-snapshot[v])*1000ULL/elapsed;
        snapshot[v]=count;
        if(v==0x80 || !rate) continue;
        if(rate>IRQ_STORM_RATE && v<SMP_RESCHEDULE_VECTOR)
            klogf(KLOG_WARN,"irq: storm? vector=0x%02x (irq%d) %llu/s",
                  v,(v>=32 && v<48) ? (int)(v-32) : -1,rate);
        for(unsigned slot=0;slot<3;slot++){
            if(rate<=top_rate[slot]) continue;
            for(unsigned k=2;k>slot;k--){ top_rate[k]=top_rate[k-1]; top_vector[k]=top_vector[k-1]; }
            top_rate[slot]=rate; top_vector[slot]=v;
            break;
        }
    }
    if(!baseline_logged){
        baseline_logged=true;
        klogf(KLOG_INFO,"irq: top rates 0x%02x=%llu/s 0x%02x=%llu/s 0x%02x=%llu/s",
              top_vector[0],top_rate[0],top_vector[1],top_rate[1],
              top_vector[2],top_rate[2]);
    }
    last_ms=now;
}

static uint32_t irq_nesting[CPU_MAX_COUNT];

static void irq_nesting_enter(void){
    uint32_t id=gdt_current_cpu_id();
    if(id<CPU_MAX_COUNT) __atomic_add_fetch(&irq_nesting[id],1,__ATOMIC_RELAXED);
}

static void irq_nesting_leave(void){
    uint32_t id=gdt_current_cpu_id();
    if(id<CPU_MAX_COUNT && __atomic_load_n(&irq_nesting[id],__ATOMIC_RELAXED))
        __atomic_sub_fetch(&irq_nesting[id],1,__ATOMIC_RELAXED);
}

bool arch_in_irq(void){
    uint32_t id=gdt_current_cpu_id();
    return id<CPU_MAX_COUNT && __atomic_load_n(&irq_nesting[id],__ATOMIC_RELAXED)!=0;
}

int syscall_entry_c(struct syscall_regs *regs) {
    scheduler_enter_kernel();
    process_fault_begin();
    bool irqs = !boot_kcall_irqs_off();
    if (irqs) arch_irq_enable();
    int64_t ret = syscall_handler(regs);
    if (irqs) arch_irq_disable();
    if (process_fault_finish()) ret = -KERR_FAULT;
    regs->rax = (uint64_t)ret;
    process_thread_checkpoint();
    signal_deliver(regs);
    (void)process_fault_finish();
    scheduler_leave_kernel();
    scheduler_resched_check();
    return regs->rcx == regs->rip && regs->r11 == regs->rflags &&
           regs->cs == ARCH_USER_CS && regs->ss == ARCH_USER_DS &&
           regs->rip < 0x00007FFFFFFFF000ULL;
}

static void isr_dispatch(uint64_t vector, uint64_t err, uint64_t rip, uint64_t cs, uint64_t rflags, struct isr_regs *regs) {
    __atomic_fetch_add(&vector_counts[vector&0xFF],1,__ATOMIC_RELAXED);
    if(vector==2 && ke_bugcheck_active()){
        struct pm_regs_x86_64 pr;
        trap_to_pm_regs(regs, arch_read_cr2(), &pr);
        ke_bugcheck_park_cpu(&pr);
    }
    if(vector==2 && smp_handle_nmi()) return;
    if(vector==SMP_SPURIOUS_VECTOR) return;
    if(vector==SMP_RESCHEDULE_VECTOR || vector==SMP_TIMER_VECTOR){
        lapic_eoi();
        if(vector==SMP_TIMER_VECTOR) scheduler_on_timer_interrupt();
        else scheduler_on_reschedule_interrupt();
        deliver_timer_signals(regs, cs);
        return;
    }
    if (vector == 44) {
        irq_nesting_enter();
        ps2_mouse_handler();
        irq_nesting_leave();
        pic_eoi(12);
        return;
    }
    if (vector == 32) {
        timer_tick();
        pic_eoi(0);
        scheduler_on_timer_interrupt();
        deliver_timer_signals(regs, cs);
        return;
    }
    if (vector >= 32 && vector < 48) {
        uint8_t irq = (uint8_t)(vector-32);
        if (irq < 16 && irq_handler_fn[irq]) {
            int (*fn)(void*) = (int(*)(void*))irq_handler_fn[irq];
            irq_nesting_enter();
            fn(irq_handler_ctx[irq]);
            irq_nesting_leave();
        }
        pic_eoi(irq);
        return;
    }
    if (vector >= 48 && vector < 256 && vector_handler_fn[vector]) {
        irq_nesting_enter();
        vector_handler_fn[vector](vector_handler_ctx[vector]);
        irq_nesting_leave();
        lapic_eoi();
        return;
    }
    if (vector == 3) {
        serial_write_string("[IDT] #BP self-test handled\n");
        return;
    }
    uint64_t cr2 = 0;
    if(vector == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    if(vector == 14) process_prepare_cow(cr2, err);
    if(vector == 14 && vmm_handle_cow_fault(process_current_address_space(), cr2, err)) return;
    if(vector == 14 && !(err & 1) && process_handle_lazy_fault(cr2, err)) return;
    if(vector == 14 && !(err & 1) && process_handle_stack_fault(cr2)) return;
    if(vector == 14 && (cs & 3) == 0 && process_absorb_fault(cr2, err)) return;
    if((cs&3)==3 && process_current_is_user()){
        scheduler_enter_kernel();
        klogf(KLOG_ERROR,
              "process: pid=%d exception=%u rip=0x%llx cr2=0x%llx",
              process_current_pid(),(uint32_t)vector,rip,cr2);
        int32_t sig = SIGSEGV;
        int32_t code = 0;
        uint64_t address = rip;
        if(vector==0 || vector==16 || vector==19){ sig = SIGFPE; code = vector==0 ? KFPE_INTDIV : 0; }
        else if(vector==6){ sig = SIGILL; code = KILL_ILLOPC; }
        else if(vector==17){ sig = SIGBUS; code = KBUS_ADRALN; }
        else if(vector==14){
            address = cr2;
            code = (err & 1) ? KSEGV_ACCERR : KSEGV_MAPERR;
            if(process_fault_past_object(cr2)){ sig = SIGBUS; code = KBUS_ADRERR; }
        }
        else if(vector==1 || vector==3) sig = SIGTRAP;
        signal_fault(sig,(struct syscall_regs*)regs,code,address);
        (void)process_fault_finish();
        scheduler_leave_kernel();
        return;
    }
    struct pm_regs_x86_64 pr;
    trap_to_pm_regs(regs, vector == 14 ? cr2 : arch_read_cr2(), &pr);
    ke_bugcheck_trap(BUGCHECK_SITE, &pr);
}

static bool irq_exit_may_preempt(uint64_t cs) {
    if ((cs & 3) == 3) return true;
    struct thread *t = scheduler_current_thread();
    return !t || !t->user_mode;
}

void isr_handler(uint64_t vector, uint64_t err, uint64_t rip, uint64_t cs, uint64_t rflags, struct isr_regs *regs) {
    isr_dispatch(vector, err, rip, cs, rflags, regs);
    if(vector>=32 && vector!=SMP_SPURIOUS_VECTOR && irq_exit_may_preempt(cs)) scheduler_irq_exit();
}

void idt_init(void) {
    for(int i=0;i<256;i++) {
        idt[i].offset_low=0; idt[i].selector=0; idt[i].ist=0;
        idt[i].type_attr=0; idt[i].offset_mid=0; idt[i].offset_high=0; idt[i].zero=0;
    }
    for(int i=0;i<256;i++) idt_set_gate(i, (uint64_t)isr_stub_table[i], 0x8E);
    idt_set_ist(2,2);
    idt_set_ist(8,1);
    idt_set_ist(18,3);
    idtp.limit = sizeof(idt)-1;
    idtp.base  = (uint64_t)&idt;
    idt_load((uint64_t)&idtp);
}

void idt_init_cpu(void) {
    uint32_t id=gdt_current_cpu_id();
    if(id==0 || id>=CPU_MAX_COUNT){ idt_load((uint64_t)&idtp); return; }
    for(unsigned n=0;n<256;n++) ap_idt[id][n]=idt[n];
    ap_idtp[id].limit=sizeof(ap_idt[id])-1;
    ap_idtp[id].base=(uint64_t)ap_idt[id];
    idt_load((uint64_t)&ap_idtp[id]);
}
