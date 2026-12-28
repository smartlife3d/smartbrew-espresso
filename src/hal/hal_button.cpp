// =================================================================================================
//  hal_button.cpp - see hal_button.h
// =================================================================================================

#include "hal_button.h"
#include "logger.h"

#include <esp_timer.h>
#include <esp_cpu.h>
#include <driver/gpio.h>

// -------------------------------------------------------------------------------------------------
// ButtonRelay
// -------------------------------------------------------------------------------------------------
void ButtonRelay::begin() {
    // De-energised before anything else can fail.
    pinMode(PIN_BTN_TRIG, OUTPUT);
    digitalWrite(PIN_BTN_TRIG, LOW);

    if (!_timer) {
        esp_timer_create_args_t args = {};
        args.callback = &ButtonRelay::releaseCb;
        args.arg      = this;
        args.dispatch_method = ESP_TIMER_TASK;
        args.name     = "sb_btn_release";
        args.skip_unhandled_events = true;
        esp_timer_create(&args, &_timer);
    }

    const uint16_t w = g_config.cfg().buttonPulseMs ? g_config.cfg().buttonPulseMs : BTN_PULSE_MS;
    portENTER_CRITICAL(&_mux);
    gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
    _widthMs            = w;
    _busy.store(false, std::memory_order_relaxed);
    _pending.store(false, std::memory_order_relaxed);
    _pendingPurpose     = ButtonPurpose::NONE;
    _pendingRequestedMs = 0;
    _armed.store(true, std::memory_order_release);
    portEXIT_CRITICAL(&_mux);

    SB_LOGI("Virtual button armed, pulse=%ums, retrigger dead time=%ums",
            _widthMs, g_config.cfg().buttonMinRetriggerMs);
}

void ButtonRelay::setPulseWidthMs(uint16_t ms) {
    if (ms < 20)  ms = 20;
    if (ms > 2000) ms = 2000;
    portENTER_CRITICAL(&_mux);
    _widthMs = ms;
    portEXIT_CRITICAL(&_mux);
    g_config.cfg().buttonPulseMs = ms;
}

ButtonResult ButtonRelay::pulseFor(uint32_t ms) {
    if (ms < 20) ms = 20;
    if (ms > 30000) ms = 30000;
    return pulseWithWidth(ms);
}

ButtonResult ButtonRelay::pulse() {
    portENTER_CRITICAL(&_mux);
    const uint32_t w = _widthMs;
    portEXIT_CRITICAL(&_mux);
    return pulseWithWidth(w);
}

ButtonResult ButtonRelay::pulseWithWidth(uint32_t widthMs) {
    const uint32_t now = millis();
    const uint32_t deadTime = (uint32_t)g_config.cfg().buttonMinRetriggerMs;

    portENTER_CRITICAL(&_mux);
    if (!_armed.load(std::memory_order_acquire)) {
        portEXIT_CRITICAL(&_mux);
        return ButtonResult::BLOCKED_DISARMED;
    }
    if (_busy.load(std::memory_order_relaxed)) {
        portEXIT_CRITICAL(&_mux);
        return ButtonResult::BLOCKED_RETRIGGER;
    }
    // Debounce the machine's own button: two pulses closer than `buttonMinRetriggerMs` would read
    // as a double-click to some machine logic boards and abort the brew instead of stopping it.
    if (_lastPulseMs != 0 && (uint32_t)(now - _lastPulseMs) < deadTime) {
        _blocked++;
        portEXIT_CRITICAL(&_mux);
        return ButtonResult::BLOCKED_RETRIGGER;
    }

    gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 1);
    _busy.store(true, std::memory_order_release);
    _activeWidthMs = widthMs;
    _lastPulseMs = now;
    _pulses++;
    portEXIT_CRITICAL(&_mux);

    // One-shot from task context: fully legal timer usage, and far more precise than polling the
    // control loop. Releases the pin after `widthMs`.
    if (_timer) {
        esp_timer_start_once(_timer, (uint64_t)widthMs * 1000ULL);
        // If disarm() raced between pin-HIGH and starting the timer, immediately stop the timer
        // and guarantee the output stays LOW.
        if (!_armed.load(std::memory_order_acquire)) {
            esp_timer_stop(_timer);
            portENTER_CRITICAL(&_mux);
            gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
            _busy.store(false, std::memory_order_release);
            portEXIT_CRITICAL(&_mux);
        }
    } else {
        // No timer available (should not happen) - fall back to the coarse service() path.
        SB_LOGE("button release timer unavailable; falling back to 100 Hz polling");
    }
    return ButtonResult::PULSED;
}

void ButtonRelay::requestPulse(ButtonPurpose purpose) {
    if (!_armed.load(std::memory_order_acquire)) return;
    const uint32_t now = millis();
    const uint32_t deadTime = (uint32_t)g_config.cfg().buttonMinRetriggerMs;
    bool fireNow = false;
    portENTER_CRITICAL(&_mux);
    if (!_armed.load(std::memory_order_acquire)) {
        portEXIT_CRITICAL(&_mux);
        return;
    }
    if (!_busy.load(std::memory_order_relaxed) &&
        (_lastPulseMs == 0 || (uint32_t)(now - _lastPulseMs) >= deadTime)) {
        _pending.store(false, std::memory_order_relaxed);
        _pendingPurpose = ButtonPurpose::NONE;
        _pendingRequestedMs = 0;
        fireNow = true;
    } else {
        _pending.store(true, std::memory_order_release);
        _pendingPurpose = purpose;
        _pendingRequestedMs = now;
    }
    portEXIT_CRITICAL(&_mux);

    if (fireNow) {
        if (pulse() == ButtonResult::BLOCKED_RETRIGGER && _armed.load(std::memory_order_acquire)) {
            portENTER_CRITICAL(&_mux);
            if (_armed.load(std::memory_order_acquire)) {
                _pending.store(true, std::memory_order_release);
                _pendingPurpose = purpose;
                _pendingRequestedMs = now;
            }
            portEXIT_CRITICAL(&_mux);
        }
    }
}

void ButtonRelay::cancelPending() {
    portENTER_CRITICAL(&_mux);
    _pending.store(false, std::memory_order_release);
    _pendingPurpose = ButtonPurpose::NONE;
    _pendingRequestedMs = 0;
    portEXIT_CRITICAL(&_mux);
}

void ButtonRelay::releaseCb(void* arg) {
    ButtonRelay* self = (ButtonRelay*)arg;
    portENTER_CRITICAL(&self->_mux);
    gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
    self->_busy.store(false, std::memory_order_release);
    portEXIT_CRITICAL(&self->_mux);
}

void ButtonRelay::abort() {
    if (_timer) esp_timer_stop(_timer);
    portENTER_CRITICAL(&_mux);
    gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
    _busy.store(false, std::memory_order_release);
    _pending.store(false, std::memory_order_release);
    _pendingPurpose = ButtonPurpose::NONE;
    _pendingRequestedMs = 0;
    portEXIT_CRITICAL(&_mux);
}

void ButtonRelay::disarm() {
    // Atomically mark disarmed and force output LOW under _mux so pulse() can never drive HIGH
    // after disarm() returns.
    portENTER_CRITICAL(&_mux);
    _armed.store(false, std::memory_order_release);
    gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
    _busy.store(false, std::memory_order_release);
    _pending.store(false, std::memory_order_release);
    _pendingPurpose = ButtonPurpose::NONE;
    _pendingRequestedMs = 0;
    portEXIT_CRITICAL(&_mux);
    if (_timer) esp_timer_stop(_timer);
}

void ButtonRelay::service() {
    if (!_armed.load(std::memory_order_acquire)) {
        if (_busy.load(std::memory_order_acquire) || _pending.load(std::memory_order_acquire)) {
            abort();
        }
        return;
    }
    const uint32_t now = millis();
    const uint32_t deadTime = (uint32_t)g_config.cfg().buttonMinRetriggerMs;
    bool expired = false;
    ButtonPurpose expiredPurpose = ButtonPurpose::NONE;
    uint32_t expiredLimitMs = 0;
    bool firePending = false;

    portENTER_CRITICAL(&_mux);
    if (!_armed.load(std::memory_order_acquire)) {
        gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
        _busy.store(false, std::memory_order_release);
        _pending.store(false, std::memory_order_release);
        _pendingPurpose = ButtonPurpose::NONE;
        _pendingRequestedMs = 0;
        portEXIT_CRITICAL(&_mux);
        return;
    }
    if (_busy.load(std::memory_order_relaxed) && (uint32_t)(now - _lastPulseMs) >= _activeWidthMs) {
        gpio_set_level((gpio_num_t)PIN_BTN_TRIG, 0);
        _busy.store(false, std::memory_order_release);
    }
    if (_pending.load(std::memory_order_relaxed)) {
        // C-07: Give STOP pulses a generous but finite expiry (at least deadTime + _widthMs + 2500ms)
        // so a STOP right after START is never dropped, while a stuck pulse cannot fire on a later shot.
        const uint32_t expiryMs = (_pendingPurpose == ButtonPurpose::STOP)
                                ? std::max<uint32_t>(3000U, deadTime + _widthMs + 2500U)
                                : std::max<uint32_t>(500U,  deadTime + _widthMs + 250U);
        if (_pendingRequestedMs != 0 && (uint32_t)(now - _pendingRequestedMs) > expiryMs) {
            expired = true;
            expiredPurpose = _pendingPurpose;
            expiredLimitMs = expiryMs;
            _pending.store(false, std::memory_order_release);
            _pendingPurpose = ButtonPurpose::NONE;
            _pendingRequestedMs = 0;
        } else if (!_busy.load(std::memory_order_relaxed)) {
            if (_lastPulseMs == 0 || (uint32_t)(now - _lastPulseMs) >= deadTime) {
                _pending.store(false, std::memory_order_release);
                _pendingPurpose = ButtonPurpose::NONE;
                _pendingRequestedMs = 0;
                firePending = true;
            }
        }
    }
    portEXIT_CRITICAL(&_mux);

    if (expired) {
        SB_LOGW("Pending button pulse (purpose=%d) expired (>%lums) - discarded",
                (int)expiredPurpose, (unsigned long)expiredLimitMs);
    } else if (firePending) {
        pulse();
    }
}

// -------------------------------------------------------------------------------------------------
// StatusLed: Blue=Boot, Green=Ready/Idle, Cyan=Brewing, Red=Fault
// -------------------------------------------------------------------------------------------------
void StatusLed::begin() {
    _brightness = g_config.cfg().ledBrightness ? g_config.cfg().ledBrightness : 10;
    _mode = g_config.cfg().ledMode ? 1 : 0;
    _manual = false;
    _nextUpdate = 0;
    if (_mode == 1) {
#if defined(PIN_LED_R) && PIN_LED_R >= 0
        pinMode(PIN_LED_R, OUTPUT);
#endif
#if defined(PIN_LED_G) && PIN_LED_G >= 0
        pinMode(PIN_LED_G, OUTPUT);
#endif
#if defined(PIN_LED_B) && PIN_LED_B >= 0
        pinMode(PIN_LED_B, OUTPUT);
#endif
    }
    // Blue on boot
    setColor(0, 0, 255);
}

void StatusLed::setMode(uint8_t mode) {
    const uint8_t next = mode ? 1 : 0;
    if (next == _mode) return;
    if (_mode == 1) {
        // Release LEDC/GPIO outputs before handing PIN_RGB_LED (GPIO48) back to RMT WS2812.
#if defined(PIN_LED_R) && PIN_LED_R >= 0
        analogWrite(PIN_LED_R, 0);
#endif
#if defined(PIN_LED_G) && PIN_LED_G >= 0
        analogWrite(PIN_LED_G, 0);
        ledcDetach(PIN_LED_G);
#endif
#if defined(PIN_LED_B) && PIN_LED_B >= 0
        analogWrite(PIN_LED_B, 0);
#endif
    } else {
#if defined(PIN_RGB_LED) && PIN_RGB_LED >= 0
        rgbLedWrite(PIN_RGB_LED, 0, 0, 0);
#endif
#if defined(PIN_LED_R) && PIN_LED_R >= 0
        pinMode(PIN_LED_R, OUTPUT);
#endif
#if defined(PIN_LED_G) && PIN_LED_G >= 0
        pinMode(PIN_LED_G, OUTPUT);
#endif
#if defined(PIN_LED_B) && PIN_LED_B >= 0
        pinMode(PIN_LED_B, OUTPUT);
#endif
    }
    _mode = next;
    setColor(_r, _g, _b);
}

void StatusLed::setBrightness(uint8_t pct) {
    _brightness = constrain(pct, 0, 100);
    setColor(_r, _g, _b);
}

void StatusLed::setColor(uint8_t r, uint8_t g, uint8_t b) {
    _r = r;
    _g = g;
    _b = b;
    const uint8_t sr = (uint8_t)(((uint16_t)r * _brightness) / 100);
    const uint8_t sg = (uint8_t)(((uint16_t)g * _brightness) / 100);
    const uint8_t sb = (uint8_t)(((uint16_t)b * _brightness) / 100);
    if (_mode == 1) {
#if defined(PIN_LED_R) && PIN_LED_R >= 0
        analogWrite(PIN_LED_R, sr);
#endif
#if defined(PIN_LED_G) && PIN_LED_G >= 0
        analogWrite(PIN_LED_G, sg);
#endif
#if defined(PIN_LED_B) && PIN_LED_B >= 0
        analogWrite(PIN_LED_B, sb);
#endif
    } else {
#if defined(PIN_RGB_LED) && PIN_RGB_LED >= 0
        rgbLedWrite(PIN_RGB_LED, sr, sg, sb);
#endif
    }
}

void StatusLed::update(uint32_t nowMs, bool brewing, bool ready, bool fault) {
    if (_manual) return;
    if ((int32_t)(nowMs - _nextUpdate) < 0) return;
    _nextUpdate = nowMs + 100; // 10 Hz refresh

    if (fault) {
        // Red: Fault
        setColor(255, 0, 0);
    } else if (brewing) {
        // Cyan: Profile Brewing active
        setColor(0, 200, 255);
    } else if (ready) {
        // Green: Ready / Idle (100% passthrough armed)
        setColor(0, 255, 0);
    } else {
        // Blue: Booting / Connecting
        setColor(0, 0, 255);
    }
}

// -------------------------------------------------------------------------------------------------
ButtonRelay  g_button;
StatusLed    g_statusLed;