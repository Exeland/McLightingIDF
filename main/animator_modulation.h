#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { MOD_SLOT_COUNT = 8, MOD_SAMPLE_MS = 30 };
enum { MOD_NONE, MOD_UPSERT, MOD_REMOVE };
enum { MOD_SET, MOD_RAMP, MOD_PULSE, MOD_SINE, MOD_SQUARE };
enum { MOD_SPEED, MOD_BRIGHTNESS, MOD_COLOR };
enum { MOD_REPLACE, MOD_ADD };

typedef struct {
    int16_t from[3], to[3];
    uint16_t duration, hold, release, phase, duty;
    uint8_t target, mix, type;
} modulation_spec_t;

typedef struct {
    modulation_spec_t spec;
    uint8_t op, slot;
    bool restart;
} modulation_command_t;

#ifdef __cplusplus
namespace animator_modulation {

struct Slot {
    uint64_t started;
    modulation_spec_t spec;
    bool occupied;
};

struct Bank {
    Slot slots[MOD_SLOT_COUNT];

    bool update(const modulation_command_t &command, uint64_t now);
    void sample(uint64_t now, int &speed, int &brightness, int &color, uint8_t *targets = nullptr) const;
};

}
#endif
