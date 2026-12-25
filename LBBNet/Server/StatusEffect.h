#pragma once
// One active status effect on a player or a mob (Server/Effects.h). id: Bedrock effect id; amp 0 = level I;
// ticks left (negative: until removed).
struct StatusEffect {
    int id = 0, amp = 0, ticks = 0;
    bool particles = true;
};
