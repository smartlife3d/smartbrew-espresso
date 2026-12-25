#include "sound_fx.h"
#include "pin_config.h"

#include <Preferences.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <math.h>
#include <string.h>

static constexpr uint32_t kSampleRate     = 44100;
static constexpr size_t   kChunkFrames    = 256;
static constexpr float    kTwoPi          = 6.28318530718f;
static constexpr uint32_t kTouchDebounceMs = 45;

static i2s_chan_handle_t s_tx_chan   = nullptr;
static QueueHandle_t     s_cue_queue = nullptr;
static volatile bool     s_enabled   = true;
static volatile bool     s_ready     = false;
static uint32_t          s_last_touch_cue_ms = 0;

// Shared PCM chunk buffer (stereo interleaved 16-bit signed)
static int16_t s_pcm_buf[kChunkFrames * 2];

static void writeSilenceMs(uint32_t durationMs) {
    if (!s_tx_chan) return;
    memset(s_pcm_buf, 0, sizeof(s_pcm_buf));
    uint32_t totalFrames = (kSampleRate * durationMs) / 1000U;
    while (totalFrames > 0) {
        size_t n = (totalFrames > kChunkFrames) ? kChunkFrames : totalFrames;
        size_t written = 0;
        i2s_channel_write(s_tx_chan, s_pcm_buf, n * 2 * sizeof(int16_t), &written, pdMS_TO_TICKS(100));
        totalFrames -= (uint32_t)n;
    }
}

static void writeTone(float startFreqHz, float endFreqHz, uint32_t durationMs,
                      float amplitude, uint32_t attackMs, uint32_t releaseMs, bool expDecay = false) {
    if (!s_tx_chan) return;
    const uint32_t totalFrames   = (kSampleRate * durationMs) / 1000U;
    const uint32_t attackFrames  = (kSampleRate * attackMs) / 1000U;
    const uint32_t releaseFrames = (kSampleRate * releaseMs) / 1000U;
    if (totalFrames == 0) return;

    float phase = 0.0f;
    uint32_t idx = 0;
    while (idx < totalFrames) {
        size_t batch = totalFrames - idx;
        if (batch > kChunkFrames) batch = kChunkFrames;

        for (size_t i = 0; i < batch; ++i) {
            uint32_t cur = idx + (uint32_t)i;
            float u = (float)cur / (float)totalFrames;
            float freq = startFreqHz + (endFreqHz - startFreqHz) * u;
            phase += kTwoPi * freq / (float)kSampleRate;
            if (phase >= kTwoPi) phase -= kTwoPi;

            float env = 1.0f;
            if (attackFrames > 0 && cur < attackFrames) {
                env = (float)cur / (float)attackFrames;
            } else if (expDecay) {
                env = expf(-4.5f * u);
            } else if (releaseFrames > 0 && cur >= totalFrames - releaseFrames) {
                env = (float)(totalFrames - cur) / (float)releaseFrames;
            }

            // Slight 2nd harmonic warmth helps the small enclosure speaker stay clear and pleasant.
            float wave = sinf(phase) + 0.14f * sinf(2.0f * phase);
            float sampleF = wave * amplitude * env * 32767.0f;
            if (sampleF > 32767.0f) sampleF = 32767.0f;
            if (sampleF < -32767.0f) sampleF = -32767.0f;
            int16_t s = (int16_t)sampleF;
            s_pcm_buf[i * 2]     = s;
            s_pcm_buf[i * 2 + 1] = s;
        }

        size_t written = 0;
        i2s_channel_write(s_tx_chan, s_pcm_buf, batch * 2 * sizeof(int16_t), &written, pdMS_TO_TICKS(100));
        idx += (uint32_t)batch;
    }
}

static void renderCue(SoundCue cue) {
    switch (cue) {
        case SoundCue::TOUCH:
            // Crisp short tactile tap click (~22 ms)
            writeTone(1400.0f, 950.0f, 22, 0.28f, 1, 0, true);
            break;

        case SoundCue::START:
            // Bright ascending 2-note chime: C6 -> E6
            writeTone(1046.5f, 1046.5f, 75,  0.35f, 5, 25);
            writeSilenceMs(15);
            writeTone(1318.5f, 1318.5f, 115, 0.35f, 5, 35);
            break;

        case SoundCue::END:
            // Warm 3-note shot complete chime: E6 -> G6 -> C7
            writeTone(1318.5f, 1318.5f, 85,  0.36f, 5, 25);
            writeSilenceMs(15);
            writeTone(1568.0f, 1568.0f, 85,  0.36f, 5, 25);
            writeSilenceMs(15);
            writeTone(2093.0f, 2093.0f, 175, 0.38f, 5, 55);
            break;

        case SoundCue::STOP:
            // Gentle descending 2-note stop / abort tone: A5 -> E5
            writeTone(880.0f, 880.0f, 75,  0.32f, 5, 25);
            writeSilenceMs(15);
            writeTone(659.3f, 659.3f, 115, 0.32f, 5, 35);
            break;
    }
    // Fade cleanly to zero before auto_clear idles DMA
    writeSilenceMs(20);
}

static void soundTask(void* param) {
    (void)param;
    SoundCue cue;
    for (;;) {
        if (xQueueReceive(s_cue_queue, &cue, portMAX_DELAY) == pdTRUE) {
            if (s_enabled) {
                renderCue(cue);
            }
        }
    }
}

void soundInit() {
    Preferences prefs;
    prefs.begin("sb_display", true);
    s_enabled = prefs.getBool("sound_on", true);
    prefs.end();

    // Configure I2S0 TX channel with imperative field assignment (ESP-IDF 5.5 safe)
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = kChunkFrames;

    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx_chan, nullptr);
    if (err != ESP_OK || s_tx_chan == nullptr) {
        Serial.printf("[Audio] Error: i2s_new_channel failed (%d)\n", (int)err);
        return;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = (gpio_num_t)I2S_BCLK_PIN;
    std_cfg.gpio_cfg.ws   = (gpio_num_t)I2S_LRC_PIN;
    std_cfg.gpio_cfg.dout = (gpio_num_t)I2S_DOUT_PIN;
    std_cfg.gpio_cfg.din  = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv   = false;

    err = i2s_channel_init_std_mode(s_tx_chan, &std_cfg);
    if (err != ESP_OK) {
        Serial.printf("[Audio] Error: i2s_channel_init_std_mode failed (%d)\n", (int)err);
        i2s_del_channel(s_tx_chan);
        s_tx_chan = nullptr;
        return;
    }

    err = i2s_channel_enable(s_tx_chan);
    if (err != ESP_OK) {
        Serial.printf("[Audio] Error: i2s_channel_enable failed (%d)\n", (int)err);
        i2s_del_channel(s_tx_chan);
        s_tx_chan = nullptr;
        return;
    }

    s_cue_queue = xQueueCreate(4, sizeof(SoundCue));
    if (!s_cue_queue) {
        Serial.println("[Audio] Error: Failed to create sound queue.");
        return;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(soundTask, "SoundTask", 3072, nullptr, 2, nullptr, 0);
    if (ok != pdPASS) {
        Serial.println("[Audio] Error: Failed to start SoundTask.");
        return;
    }

    s_ready = true;
    Serial.printf("[Audio] PCM5101 I2S speaker ready (BCLK=%d, LRC=%d, DOUT=%d, %s).\n",
                  I2S_BCLK_PIN, I2S_LRC_PIN, I2S_DOUT_PIN, s_enabled ? "ON" : "MUTED");
}

void soundPlay(SoundCue cue) {
    if (!s_ready || !s_enabled || !s_cue_queue) return;

    if (cue == SoundCue::TOUCH) {
        uint32_t now = millis();
        if ((uint32_t)(now - s_last_touch_cue_ms) < kTouchDebounceMs) {
            return;
        }
        s_last_touch_cue_ms = now;
    }

    (void)xQueueSend(s_cue_queue, &cue, 0);
}

void soundSetEnabled(bool enabled) {
    s_enabled = enabled;
    Preferences prefs;
    prefs.begin("sb_display", false);
    prefs.putBool("sound_on", enabled);
    prefs.end();
}

bool soundIsEnabled() {
    return s_enabled;
}
