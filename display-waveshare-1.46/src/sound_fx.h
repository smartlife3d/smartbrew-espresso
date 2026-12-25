#pragma once

#include <Arduino.h>
#include <stdint.h>

enum class SoundCue : uint8_t {
    TOUCH,  // Short crisp tactile tap tick (~22 ms)
    START,  // Bright ascending 2-note brew start chime (C6 -> E6)
    END,    // Warm 3-note shot complete chime (E6 -> G6 -> C7)
    STOP    // Gentle descending 2-note manual stop / abort tone (A5 -> E5)
};

void soundInit();
void soundPlay(SoundCue cue);
void soundSetEnabled(bool enabled);
bool soundIsEnabled();
