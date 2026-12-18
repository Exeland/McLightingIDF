/*
 * @FilePath: animator_modulation.cpp
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "animator_modulation.h"

#include <algorithm>

namespace animator_modulation
{
    namespace
    {
        constexpr int32_t unit = 4096;

        // Raised cosine over the first half-cycle, sampled every 1/128 cycle.
        constexpr uint16_t rise[] = {
            0, 2, 10, 22, 39, 61, 88, 120,
            156, 197, 242, 291, 345, 403, 465, 531,
            600, 673, 749, 828, 910, 995, 1083, 1172,
            1264, 1358, 1453, 1550, 1648, 1747, 1847, 1948,
            2048, 2148, 2249, 2349, 2448, 2546, 2643, 2738,
            2832, 2924, 3013, 3101, 3186, 3268, 3347, 3423,
            3496, 3565, 3631, 3693, 3751, 3805, 3854, 3899,
            3940, 3976, 4008, 4035, 4057, 4074, 4086, 4094,
            4096};

        int32_t sine_weight(uint32_t phase)
        {
            if (phase > unit / 2)
                phase = unit - phase;
            const unsigned index = phase / 32;
            const unsigned fraction = phase % 32;
            if (!fraction)
                return rise[index];
            return rise[index] + ((rise[index + 1] - rise[index]) * fraction + 16) / 32;
        }

        bool weight(const Slot &slot, uint64_t now, int32_t &value)
        {
            const auto &spec = slot.spec;
            const uint64_t elapsed = now >= slot.started ? now - slot.started : 0;
            switch (spec.type)
            {
            case MOD_SET:
                value = unit;
                break;
            case MOD_RAMP:
                value = std::min<uint64_t>(elapsed, spec.duration) * unit / spec.duration;
                break;
            case MOD_PULSE:
            {
                const unsigned release_start = unsigned(spec.duration) + spec.hold;
                const unsigned end = release_start + spec.release;
                if (elapsed >= end)
                    return false;
                if (elapsed < spec.duration)
                    value = elapsed * unit / spec.duration;
                else if (elapsed < release_start)
                    value = unit;
                else
                    value = (end - elapsed) * unit / spec.release;
                break;
            }
            default:
            {
                const uint32_t elapsed_in_cycle = elapsed % spec.duration;
                // Exact duty comparison, independent of fixed-point phase rounding.
                const uint32_t cycle = uint32_t(spec.duration) * 1000;
                const uint32_t phase = (elapsed_in_cycle * 1000 + uint32_t(spec.phase) * spec.duration) % cycle;
                value = spec.type == MOD_SQUARE
                            ? (phase < uint32_t(spec.duty) * spec.duration ? unit : 0)
                            : sine_weight(uint64_t(phase) * unit / cycle);
                break;
            }
            }
            return true;
        }

        bool equal_spec(const modulation_spec_t &a, const modulation_spec_t &b)
        {
            return a.target == b.target && a.mix == b.mix && a.type == b.type &&
                   a.duration == b.duration && a.hold == b.hold && a.release == b.release &&
                   a.phase == b.phase && a.duty == b.duty &&
                   std::equal(a.from, a.from + 3, b.from) && std::equal(a.to, a.to + 3, b.to);
        }

        int channel(int32_t value)
        {
            return std::min(255, std::max<int32_t>(0, value + unit / 2) / unit);
        }
    }

    bool Bank::update(const modulation_command_t &command, uint64_t now)
    {
        if (command.slot >= MOD_SLOT_COUNT || command.op == MOD_NONE)
            return false;
        auto &slot = slots[command.slot];
        if (command.op == MOD_REMOVE)
        {
            const bool changed = slot.occupied;
            slot = {};
            return changed;
        }
        const auto &next = command.spec;
        const auto &old = slot.spec;
        if (slot.occupied && !command.restart && equal_spec(old, next))
            return false;
        const bool preserve_phase = slot.occupied && !command.restart &&
                                    (next.type == MOD_SINE || next.type == MOD_SQUARE) &&
                                    next.type == old.type && next.target == old.target && next.mix == old.mix &&
                                    next.duration == old.duration && next.phase == old.phase;
        if (!preserve_phase)
            slot.started = now;
        slot.spec = next;
        slot.occupied = true;
        return true;
    }

    void Bank::sample(uint64_t now, int &speed, int &brightness, int &color, uint8_t *targets) const
    {
        // Five scalar channels: speed, brightness, then RGB.
        int32_t base[] = {speed * unit, brightness * unit, (color >> 16 & 255) * unit,
                          (color >> 8 & 255) * unit, (color & 255) * unit};
        int32_t add[5] = {};
        if (targets)
            *targets = 0;
        for (const auto &slot : slots)
        {
            int32_t blend;
            if (!slot.occupied || !weight(slot, now, blend))
                continue;
            const auto &spec = slot.spec;
            if (targets)
                *targets |= 1U << spec.target;
            const unsigned count = spec.target == MOD_COLOR ? 3 : 1;
            for (unsigned index = 0; index < count; ++index)
            {
                const unsigned output = spec.target + index;
                const int32_t value = spec.from[index] * unit +
                                      (spec.to[index] - spec.from[index]) * blend;
                if (spec.mix == MOD_ADD)
                    add[output] += value;
                else
                    base[output] = value;
            }
        }
        speed = channel(base[0] + add[0]);
        brightness = channel(base[1] + add[1]);
        color = (channel(base[2] + add[2]) << 16) | (channel(base[3] + add[3]) << 8) |
                channel(base[4] + add[4]);
    }
}
