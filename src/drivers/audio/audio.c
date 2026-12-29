#include <arch/x86_64/include/portio.h>
#include <uapi/drivers/audio.h>
#include "audio.h"
#include "audio_hda.h"
#include <kernel/process/scheduler.h>
#include <kernel/sync/spinlock.h>
#include "../../kernel/core/system_info.h"
#include "../../kernel/diagnostics/klog.h"
#include "../../lib/string.h"

#ifndef AUDIO_VERBOSE
#define AUDIO_VERBOSE 0
#endif
#define audio_dbg(msg) do { if (AUDIO_VERBOSE) klog(KLOG_DEBUG, msg); } while (0)
#define audio_dbgf(...) do { if (AUDIO_VERBOSE) klogf(KLOG_DEBUG, __VA_ARGS__); } while (0)

#define PIT_CHANNEL2_PORT 0x42
#define PIT_COMMAND_PORT  0x43
#define SPEAKER_PORT      0x61
#define PIT_FREQUENCY     1193180U
#define AUDIO_DEFAULT_VOLUME 65

struct audio_master_bus {
    uint8_t volume;
    bool muted;
    uint32_t active_backend;
    uint32_t available_backends;
    bool pcm_ready;
    bool test_active;
    uint8_t test_step;
    uint64_t next_step_ms;
    bool sfx_active;
    uint64_t sfx_end_ms;
};

#define AUDIO_TONE_FREQ_MIN_HZ 30U
#define AUDIO_TONE_FREQ_MAX_HZ 8000U
#define AUDIO_TONE_MAX_DURATION_MS 5000U

// PCM: программа кладёт кадры в pcm_stage, ядро дописывает их в кольцо DMA сразу
// за позицией карты. Сыгранное затирается тишиной: опоздали с подкачкой, значит
// будет пауза, а не заевшая пластинка.
#define PCM_STAGE_FRAMES 49152U
#define PCM_PUSH_MAX_FRAMES 4096U
#define PCM_COPY_FRAMES 128U
#define PCM_RING_GUARD 512U
#define PCM_IDLE_STOP_MS 2000U
#define PCM_POLL_MS 10U

static int16_t pcm_stage[PCM_STAGE_FRAMES][2];
static uint32_t pcm_read_idx;
static uint32_t pcm_count;
static int16_t pcm_last_mono;
static bool pcm_eos;
static bool pcm_playing;
static bool pcm_thread_alive;
static uint32_t pcm_ring_pos;
static uint32_t pcm_ring_queued;
static uint64_t pcm_last_data_ms;
static uint32_t pcm_underruns;
static spinlock_t pcm_lock = SPINLOCK_INIT;

static struct audio_master_bus master_bus;

static const uint16_t test_frequencies[] = {
    880,
    1175,
    1568
};

static const uint16_t test_durations_ms[] = {
    90,
    90,
    120
};

static uint8_t clamp_volume(uint8_t volume) {
    return volume > 100 ? 100 : volume;
}

static void pc_speaker_off(void) {
    uint8_t state = inb(SPEAKER_PORT);
    audio_dbgf("audio: PC speaker off port=0x61 before=0x%02x", state);
    outb(SPEAKER_PORT, state & (uint8_t)~0x03);
}

static void pc_speaker_tone(uint32_t frequency_hz) {
    audio_dbgf("audio: PC speaker tone request freq=%u volume=%u mute=%u",
          frequency_hz, master_bus.volume, master_bus.muted ? 1 : 0);
    if (frequency_hz == 0 || master_bus.muted || master_bus.volume == 0) {
        pc_speaker_off();
        return;
    }

    uint32_t divisor = PIT_FREQUENCY / frequency_hz;
    if (divisor == 0) {
        divisor = 1;
    }

    outb(PIT_COMMAND_PORT, 0xB6);
    outb(PIT_CHANNEL2_PORT, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL2_PORT, (uint8_t)((divisor >> 8) & 0xFF));

    uint8_t state = inb(SPEAKER_PORT);
    outb(SPEAKER_PORT, state | 0x03);
}

static void stop_test_sound(void) {
    audio_dbgf("audio: test stop backend=%u step=%u",
          master_bus.active_backend, master_bus.test_step);
    master_bus.test_active = false;
    master_bus.test_step = 0;
    master_bus.next_step_ms = 0;
    hda_stop_tone();
    pc_speaker_off();
}

static void start_pc_speaker_test(void) {
    audio_dbg("audio: PC speaker test sequence begin");
    master_bus.test_active = true;
    master_bus.test_step = 0;
    master_bus.next_step_ms = system_info_uptime_ms() + test_durations_ms[0];
    pc_speaker_tone(test_frequencies[0]);
}

void audio_stop_tone(void) {
    if (master_bus.sfx_active) {
        audio_dbg("audio: sfx tone stop");
    }
    master_bus.sfx_active = false;
    master_bus.sfx_end_ms = 0;
    hda_stop_tone();
    pc_speaker_off();
}

void audio_play_tone(uint32_t frequency_hz, uint32_t duration_ms) {
    if (frequency_hz < AUDIO_TONE_FREQ_MIN_HZ
        || frequency_hz > AUDIO_TONE_FREQ_MAX_HZ
        || duration_ms == 0) {
        klogf(KLOG_ERROR,
              "audio: sfx tone rejected reason=BAD_ARGUMENT freq=%u dur=%u",
              frequency_hz, duration_ms);
        audio_stop_tone();
        return;
    }
    if (duration_ms > AUDIO_TONE_MAX_DURATION_MS) {
        duration_ms = AUDIO_TONE_MAX_DURATION_MS;
    }
    if (master_bus.muted || master_bus.volume == 0) {
        klog(KLOG_WARN, "audio: sfx tone ignored while master bus is muted or zero");
        audio_stop_tone();
        return;
    }
    stop_test_sound();
    audio_pcm_stop_stream();
    if (master_bus.pcm_ready) {
        if (!hda_play_tone((uint16_t)frequency_hz, master_bus.volume)) {
            klog(KLOG_WARN, "audio: HDA sfx tone failed, legacy fallback");
            pc_speaker_tone(frequency_hz);
        }
    } else {
        pc_speaker_tone(frequency_hz);
    }
    master_bus.sfx_active = true;
    master_bus.sfx_end_ms = system_info_uptime_ms() + duration_ms;
    audio_dbgf("audio: sfx tone start freq=%u dur=%u", frequency_hz, duration_ms);
}

static void pcm_reset_locked(void) {
    pcm_read_idx = 0;
    pcm_count = 0;
    pcm_last_mono = 0;
    pcm_eos = false;
    pcm_playing = false;
    pcm_ring_queued = 0;
}

static void pcm_advance_locked(void) {
    int16_t *ring = hda_pcm_ring();
    uint32_t pos = hda_pcm_position() / 4U % HDA_RING_FRAMES;
    uint32_t played = (pos + HDA_RING_FRAMES - pcm_ring_pos) % HDA_RING_FRAMES;
    for (uint32_t i = 0; i < played; i++) {
        uint32_t at = (pcm_ring_pos + i) % HDA_RING_FRAMES;
        ring[at * 2] = 0;
        ring[at * 2 + 1] = 0;
    }
    pcm_ring_pos = pos;
    if (pcm_ring_queued && played > pcm_ring_queued && !pcm_eos) {
        pcm_underruns++;
    }
    pcm_ring_queued = played < pcm_ring_queued ? pcm_ring_queued - played : 0;
}

static void pcm_feed_locked(void) {
    int16_t *ring = hda_pcm_ring();
    int32_t gain = master_bus.muted ? 0 : (int32_t)master_bus.volume;
    if (pcm_count && pcm_ring_queued < PCM_RING_GUARD / 4U) {
        pcm_ring_queued = PCM_RING_GUARD;
    }
    while (pcm_count && pcm_ring_queued < HDA_RING_FRAMES - PCM_RING_GUARD) {
        uint32_t at = (pcm_ring_pos + pcm_ring_queued) % HDA_RING_FRAMES;
        ring[at * 2] = (int16_t)(pcm_stage[pcm_read_idx][0] * gain / 100);
        ring[at * 2 + 1] = (int16_t)(pcm_stage[pcm_read_idx][1] * gain / 100);
        pcm_read_idx = (pcm_read_idx + 1U) % PCM_STAGE_FRAMES;
        pcm_count--;
        pcm_ring_queued++;
    }
}

int32_t audio_pcm_push(const int16_t *samples, uint32_t frames, bool stereo44) {
    if (!samples || frames == 0 || frames > PCM_PUSH_MAX_FRAMES) {
        return -1;
    }
    if (!master_bus.pcm_ready) {
        return -3;
    }
    uint32_t channels = stereo44 ? 2U : 1U;
    uint32_t factor = stereo44 ? 1U : 2U;
    int16_t chunk[PCM_COPY_FRAMES * 2U];
    uint32_t done = 0;
    while (done < frames) {
        uint32_t count = frames - done < PCM_COPY_FRAMES ? frames - done : PCM_COPY_FRAMES;
        memcpy(chunk, samples + done * channels, count * channels * sizeof(chunk[0]));
        uint64_t flags = spin_lock_irqsave(&pcm_lock);
        uint32_t need = (done ? count : frames) * factor;
        if (need > PCM_STAGE_FRAMES - pcm_count) {
            spin_unlock_irqrestore(&pcm_lock, flags);
            return done ? (int32_t)done : -2;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint32_t at = (pcm_read_idx + pcm_count) % PCM_STAGE_FRAMES;
            if (stereo44) {
                pcm_stage[at][0] = chunk[i * 2];
                pcm_stage[at][1] = chunk[i * 2 + 1];
            } else {
                int16_t middle = (int16_t)(((int32_t)pcm_last_mono + chunk[i]) / 2);
                pcm_last_mono = chunk[i];
                pcm_stage[at][0] = middle;
                pcm_stage[at][1] = middle;
                at = (at + 1U) % PCM_STAGE_FRAMES;
                pcm_stage[at][0] = chunk[i];
                pcm_stage[at][1] = chunk[i];
            }
            pcm_count += factor;
        }
        pcm_last_data_ms = system_info_uptime_ms();
        if (pcm_playing) {
            pcm_advance_locked();
            pcm_feed_locked();
        }
        spin_unlock_irqrestore(&pcm_lock, flags);
        done += count;
    }
    return (int32_t)frames;
}

void audio_pcm_eos(void) {
    pcm_eos = true;
}

int32_t audio_pcm_queued(void) {
    uint64_t flags = spin_lock_irqsave(&pcm_lock);
    int32_t queued = pcm_playing ? (int32_t)(pcm_count + pcm_ring_queued) : -1;
    spin_unlock_irqrestore(&pcm_lock, flags);
    return queued;
}

static void audio_pcm_update(void) {
    uint64_t flags = spin_lock_irqsave(&pcm_lock);
    if (pcm_playing) {
        pcm_advance_locked();
        pcm_feed_locked();
        bool empty = pcm_count == 0 && pcm_ring_queued == 0;
        if (empty && (pcm_eos || system_info_uptime_ms() - pcm_last_data_ms > PCM_IDLE_STOP_MS)) {
            hda_pcm_stop();
            pcm_reset_locked();
        }
    }
    spin_unlock_irqrestore(&pcm_lock, flags);
}

// Живёт, пока играет звук. Без него убитая посреди звука программа оставила бы
// карту крутить последний кусок кольца до бесконечности.
static void pcm_thread(void *arg) {
    (void)arg;
    for (;;) {
        audio_pcm_update();
        uint64_t flags = spin_lock_irqsave(&pcm_lock);
        bool playing = pcm_playing;
        if (!playing) {
            pcm_thread_alive = false;
        }
        spin_unlock_irqrestore(&pcm_lock, flags);
        if (!playing) {
            scheduler_exit();
            return;
        }
        scheduler_sleep(PCM_POLL_MS);
    }
}

bool audio_pcm_start(void) {
    stop_test_sound();
    audio_stop_tone();
    if (!master_bus.pcm_ready) {
        klog(KLOG_WARN, "audio: PCM start rejected reason=PCM_NOT_READY");
        return false;
    }
    uint64_t flags = spin_lock_irqsave(&pcm_lock);
    hda_pcm_stop();
    pcm_playing = false;
    if (pcm_count == 0) {
        spin_unlock_irqrestore(&pcm_lock, flags);
        klog(KLOG_WARN, "audio: PCM start rejected reason=EMPTY_STAGE");
        return false;
    }
    memset(hda_pcm_ring(), 0, HDA_RING_FRAMES * 4U);
    if (!hda_pcm_prepare()) {
        pcm_reset_locked();
        spin_unlock_irqrestore(&pcm_lock, flags);
        klog(KLOG_ERROR, "audio: PCM stream reset failed");
        return false;
    }
    pcm_ring_pos = hda_pcm_position() / 4U % HDA_RING_FRAMES;
    pcm_ring_queued = 0;
    pcm_last_data_ms = system_info_uptime_ms();
    pcm_feed_locked();
    pcm_underruns = 0;
    pcm_playing = hda_pcm_start();
    if (!pcm_playing) {
        pcm_reset_locked();
    }
    bool started = pcm_playing;
    bool spawn = started && !pcm_thread_alive;
    if (spawn) {
        pcm_thread_alive = true;
    }
    spin_unlock_irqrestore(&pcm_lock, flags);
    if (spawn && scheduler_create_thread(pcm_thread, 0, "audio", 3, -1) < 0) {
        klog(KLOG_WARN, "audio: cannot start the PCM thread");
        pcm_thread_alive = false;
    }
    return started;
}

void audio_pcm_stop_stream(void) {
    uint64_t flags = spin_lock_irqsave(&pcm_lock);
    uint32_t underruns = pcm_playing ? pcm_underruns : 0;
    hda_pcm_stop();
    pcm_reset_locked();
    spin_unlock_irqrestore(&pcm_lock, flags);
    if (underruns) {
        klogf(KLOG_INFO, "audio: PCM stream had %u underruns", underruns);
    }
}

void audio_init(void) {
    klog(KLOG_INFO, "audio: init begin");
    master_bus.volume = AUDIO_DEFAULT_VOLUME;
    master_bus.muted = false;
    master_bus.active_backend = AUDIO_BACKEND_PC_SPEAKER;
    master_bus.available_backends = AUDIO_BACKEND_PC_SPEAKER;
    master_bus.pcm_ready = false;
    master_bus.test_active = false;
    master_bus.test_step = 0;
    master_bus.next_step_ms = 0;
    master_bus.sfx_active = false;
    master_bus.sfx_end_ms = 0;
    pcm_reset_locked();
    pc_speaker_off();
    klog(KLOG_INFO, "audio: probing HDA devices before backend selection");
    hda_init();
    if (hda_is_present()) {
        master_bus.available_backends |= AUDIO_BACKEND_HDA;
        master_bus.pcm_ready = hda_pcm_output_ready();
        if (master_bus.pcm_ready) {
            master_bus.active_backend = AUDIO_BACKEND_HDA;
            klogf(KLOG_OK, "audio: automatic HDA selection succeeded device=%u",
                  hda_selected_output_device());
        } else {
            klogf(KLOG_WARN,
                  "audio: legacy fallback reason=HDA_PCM_NOT_READY discovered_outputs=%u",
                  hda_output_device_count());
        }
        klogf(KLOG_INFO,
              "audio: HDA probe result present=1 pcm_ready=%u outputs=%u selected=%u",
              master_bus.pcm_ready ? 1 : 0, hda_output_device_count(),
              hda_selected_output_device());
    } else {
        klog(KLOG_WARN,
             "audio: legacy fallback reason=HDA_CONTROLLER_NOT_FOUND");
    }
    if(master_bus.pcm_ready)
        (void)hda_set_master_volume(master_bus.volume,master_bus.muted);
    klogf(KLOG_INFO, "audio: master bus volume=%u mute=%u backend=%u available=0x%x pcm=%u",
          master_bus.volume, master_bus.muted ? 1 : 0,
          master_bus.active_backend, master_bus.available_backends,
          master_bus.pcm_ready ? 1 : 0);
}

void audio_get_status(struct audio_status *status) {
    if (!status) {
        klog(KLOG_ERROR, "audio: status request rejected reason=NULL_OUTPUT");
        return;
    }

    audio_update();
    struct hda_output_device_info device = {0};
    uint32_t hda_selected = hda_selected_output_device();
    bool have_hda_device = hda_get_output_device(hda_selected, &device);
    audio_dbgf("audio: status volume=%u mute=%u backend=%u available=0x%x pcm=%u test=%u devices=%u selected=%u codec=%u dac=%u pin=%u",
          master_bus.volume, master_bus.muted ? 1 : 0, master_bus.active_backend,
          master_bus.available_backends, master_bus.pcm_ready ? 1 : 0,
          master_bus.test_active ? 1 : 0, 1U + hda_output_device_count(),
          master_bus.active_backend == AUDIO_BACKEND_HDA ? hda_selected + 1U : 0U,
          have_hda_device ? device.codec_address : 0,
          have_hda_device ? device.dac_node : 0,
          have_hda_device ? device.pin_node : 0);
    status->volume = master_bus.volume;
    status->muted = master_bus.muted ? 1 : 0;
    status->backend = master_bus.active_backend;
    status->available_backends = master_bus.available_backends;
    status->pcm_ready = master_bus.pcm_ready ? 1 : 0;
    status->test_active = master_bus.test_active ? 1 : 0;
    status->output_device_count = 1U + hda_output_device_count();
    status->selected_output_device = master_bus.active_backend == AUDIO_BACKEND_HDA
        ? hda_selected + 1U : 0U;
    status->hda_codec = have_hda_device ? device.codec_address : 0;
    status->hda_dac_node = have_hda_device ? device.dac_node : 0;
    status->hda_pin_node = have_hda_device ? device.pin_node : 0;
}

uint8_t audio_get_volume(void) {
    return master_bus.volume;
}

bool audio_is_muted(void) {
    return master_bus.muted;
}

void audio_set_volume(uint8_t volume) {
    uint8_t next_volume = clamp_volume(volume);
    if (next_volume != master_bus.volume) {
        klogf(KLOG_INFO, "audio: master volume %u -> %u",
              master_bus.volume, next_volume);
    }
    master_bus.volume = next_volume;
    audio_dbgf("audio: master state volume=%u mute=%u test=%u",
          master_bus.volume, master_bus.muted ? 1 : 0,
          master_bus.test_active ? 1 : 0);
    if (master_bus.volume > 0) {
        master_bus.muted = false;
    }
    if (master_bus.muted || master_bus.volume == 0) {
        stop_test_sound();
        audio_stop_tone();
    }
    if(master_bus.pcm_ready)
        (void)hda_set_master_volume(master_bus.volume,master_bus.muted);
}

void audio_set_muted(bool muted) {
    if (master_bus.muted != muted) {
        klogf(KLOG_INFO, "audio: master mute=%u", muted ? 1 : 0);
    }
    master_bus.muted = muted;
    audio_dbgf("audio: master state volume=%u mute=%u test=%u",
          master_bus.volume, master_bus.muted ? 1 : 0,
          master_bus.test_active ? 1 : 0);
    if (master_bus.muted) {
        stop_test_sound();
        audio_stop_tone();
    }
    if(master_bus.pcm_ready)
        (void)hda_set_master_volume(master_bus.volume,master_bus.muted);
}

void audio_adjust_volume(int8_t delta) {
    int16_t next_volume = (int16_t)master_bus.volume + delta;

    if (next_volume < 0) {
        next_volume = 0;
    }
    if (next_volume > 100) {
        next_volume = 100;
    }

    audio_set_volume((uint8_t)next_volume);
}

bool audio_select_output_device(uint32_t index) {
    uint32_t count = 1U + hda_output_device_count();
    klogf(KLOG_INFO,
          "audio: output selection request index=%u count=%u current_backend=%u",
          index, count, master_bus.active_backend);
    if (index >= count) {
        klogf(KLOG_ERROR,
              "audio: output selection rejected reason=INDEX_OUT_OF_RANGE index=%u count=%u",
              index, count);
        return false;
    }
    stop_test_sound();
    audio_stop_tone();
    audio_pcm_stop_stream();
    if (index == 0) {
        master_bus.active_backend = AUDIO_BACKEND_PC_SPEAKER;
        master_bus.pcm_ready = false;
        klog(KLOG_OK, "audio: output device selected index=0 backend=PC_SPEAKER");
        return true;
    }
    uint32_t hda_index = index - 1U;
    if (!hda_select_output_device(hda_index)) {
        master_bus.active_backend = AUDIO_BACKEND_PC_SPEAKER;
        master_bus.pcm_ready = false;
        klogf(KLOG_ERROR,
              "audio: HDA output selection failed index=%u hda_index=%u fallback=PC_SPEAKER",
              index, hda_index);
        return false;
    }
    master_bus.active_backend = AUDIO_BACKEND_HDA;
    master_bus.pcm_ready = true;
    (void)hda_set_master_volume(master_bus.volume,master_bus.muted);
    klogf(KLOG_OK, "audio: output device selected index=%u backend=HDA hda_index=%u",
          index, hda_index);
    return true;
}

void audio_play_test_sound(void) {
    klogf(KLOG_INFO, "audio: test request mute=%u volume=%u backend=%u pcm=%u active=%u",
          master_bus.muted ? 1 : 0, master_bus.volume, master_bus.active_backend,
          master_bus.pcm_ready ? 1 : 0, master_bus.test_active ? 1 : 0);
    audio_stop_tone();
    audio_pcm_stop_stream();
    if (master_bus.muted || master_bus.volume == 0) {
        klog(KLOG_WARN, "audio: test sound ignored while master bus is muted or zero");
        return;
    }

    if (master_bus.pcm_ready) {
        klog(KLOG_INFO, "audio: starting HDA PCM test path");
        if (!hda_play_tone(test_frequencies[0], master_bus.volume)) {
            klog(KLOG_WARN, "audio: HDA PCM test could not start");
        } else {
            master_bus.test_active = true;
            master_bus.test_step = 0;
            master_bus.next_step_ms = system_info_uptime_ms() + test_durations_ms[0];
        }
        return;
    }

    klogf(KLOG_WARN,
          "audio: test using legacy path reason=PCM_NOT_READY backend=%u hda_present=%u hda_outputs=%u",
          master_bus.active_backend, hda_is_present() ? 1 : 0,
          hda_output_device_count());
    start_pc_speaker_test();
}

void audio_update(void) {
    audio_pcm_update();
    if (master_bus.sfx_active) {
        if (master_bus.muted || master_bus.volume == 0) {
            audio_stop_tone();
        } else if (system_info_uptime_ms() >= master_bus.sfx_end_ms) {
            audio_stop_tone();
        }
    }
    if (!master_bus.test_active) {
        return;
    }
    if (master_bus.muted || master_bus.volume == 0) {
        stop_test_sound();
        return;
    }

    uint64_t now = system_info_uptime_ms();
    if (now < master_bus.next_step_ms) {
        return;
    }

    master_bus.test_step++;
    if (master_bus.test_step >= sizeof(test_frequencies) / sizeof(test_frequencies[0])) {
        klog(KLOG_INFO, "audio: test sequence complete");
        stop_test_sound();
        return;
    }

    master_bus.next_step_ms = now + test_durations_ms[master_bus.test_step];
    if (master_bus.pcm_ready) {
        if (!hda_play_tone(test_frequencies[master_bus.test_step], master_bus.volume)) {
            klog(KLOG_WARN, "audio: HDA PCM tone step failed");
            stop_test_sound();
        }
    } else {
        pc_speaker_tone(test_frequencies[master_bus.test_step]);
    }
}
