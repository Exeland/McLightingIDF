#include "../../main/animator_modulation.h"

#include <cassert>
#include <cmath>

using animator_modulation::Bank;

static int sample(const Bank &bank, uint64_t now, int base = 100)
{
    int brightness = 100, rgb = 0;
    bank.sample(now, base, brightness, rgb);
    return base;
}

static modulation_command_t command(unsigned slot, unsigned type, unsigned mix,
                                    int from, int to, unsigned duration = 0)
{
    modulation_command_t result = {};
    result.op = MOD_UPSERT;
    result.slot = slot;
    result.spec.type = type;
    result.spec.mix = mix;
    result.spec.from[0] = from;
    result.spec.to[0] = to;
    result.spec.duration = duration;
    return result;
}

int main()
{
    Bank bank = {};
    auto ramp = command(0, MOD_RAMP, MOD_REPLACE, 0, 200, 200);
    const uint64_t start = uint64_t(1) << 42;
    assert(bank.update(ramp, start));
    assert(sample(bank, start) == 0);
    assert(sample(bank, start + 75) == 75);
    assert(sample(bank, start + 101) == 101);
    assert(sample(bank, start + 500) == 200);

    auto pulse = command(1, MOD_PULSE, MOD_ADD, 0, 100, 100);
    pulse.spec.hold = 40;
    pulse.spec.release = 100;
    assert(bank.update(pulse, start));
    pulse.slot = 3;
    pulse.spec.to[0] = -70;
    assert(bank.update(pulse, start + 30));
    assert(sample(bank, start + 50) == 86);
    assert(sample(bank, start + 140) == 170);
    assert(sample(bank, start + 241) == 180);
    assert(sample(bank, start + 270) == 200);
    assert(!bank.update(pulse, start + 300));
    pulse.restart = true;
    assert(bank.update(pulse, start + 300));
    assert(sample(bank, start + 400) == 130);

    bank = {};
    assert(bank.update(command(6, MOD_SET, MOD_REPLACE, 0, 240), start));
    assert(bank.update(command(1, MOD_SET, MOD_REPLACE, 0, 40), start));
    assert(bank.update(command(2, MOD_SET, MOD_ADD, 0, 100), start));
    assert(sample(bank, start) == 255);
    assert(bank.update(command(3, MOD_SET, MOD_ADD, 0, -110), start));
    assert(sample(bank, start) == 230);
    auto remove = command(6, MOD_SET, MOD_REPLACE, 0, 0);
    remove.op = MOD_REMOVE;
    assert(bank.update(remove, start));
    assert(!bank.update(remove, start));
    assert(sample(bank, start) == 30);

    bank = {};
    auto sine = command(0, MOD_SINE, MOD_REPLACE, 0, 250, 1000);
    assert(bank.update(sine, start));
    for (unsigned ms = 0; ms < 1000; ++ms) {
        const double expected = 125 * (1 - std::cos(ms * 6.283185307179586 / 1000));
        assert(std::abs(sample(bank, start + ms) - expected) < 1.0);
    }
    sine.spec.to[0] = 100;
    assert(bank.update(sine, start + 250));
    assert(sample(bank, start + 250) == 50);
    sine.spec.duration = 2000;
    assert(bank.update(sine, start + 251));
    assert(sample(bank, start + 251) == 0);
    auto square = command(1, MOD_SQUARE, MOD_REPLACE, 30, 230, 120);
    square.spec.duty = 250;
    assert(bank.update(square, start));
    assert(sample(bank, start + 29) == 230);
    assert(sample(bank, start + 30) == 30);
    assert(sample(bank, start + 120) == 230);

    auto rgb = command(2, MOD_RAMP, MOD_REPLACE, 255, 0, 100);
    rgb.spec.target = MOD_COLOR;
    rgb.spec.to[2] = 255;
    assert(bank.update(rgb, start));
    int speed = 10, brightness = 127, color = 0;
    bank.sample(start + 50, speed, brightness, color);
    assert(speed == 30 && brightness == 127 && color == 0x800080);
}
