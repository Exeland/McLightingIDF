#include "../../main/animator_modulation.h"

#include <iostream>

int main()
{
    animator_modulation::Bank bank = {};
    char action;
    uint64_t time;
    while (std::cin >> action >> time) {
        if (action == 's') {
            int speed = 100, brightness = 100, color = 0xff0000;
            bank.sample(time, speed, brightness, color);
            std::cout << speed << ' ' << brightness << ' ' << color << '\n';
            continue;
        }
        modulation_command_t cmd = {};
        unsigned slot, type, target, mix, restart;
        std::cin >> slot;
        cmd.slot = slot;
        cmd.op = action == 'u' ? MOD_UPSERT : MOD_REMOVE;
        if (cmd.op == MOD_UPSERT) {
            std::cin >> type >> target >> mix >> restart
                >> cmd.spec.duration >> cmd.spec.hold >> cmd.spec.release;
            cmd.spec.type = type;
            cmd.spec.target = target;
            cmd.spec.mix = mix;
            cmd.restart = restart;
            for (auto &value : cmd.spec.from) std::cin >> value;
            for (auto &value : cmd.spec.to) std::cin >> value;
        }
        if (!std::cin || slot >= MOD_SLOT_COUNT) return 1;
        bank.update(cmd, time);
    }
    return std::cin.eof() ? 0 : 1;
}
