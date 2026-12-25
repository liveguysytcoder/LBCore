#include "Experience.h"
#include "../Packets/UpdateAttributesPacket.h"
#include "../Packets/GamePacketSender.h"
#include "../World/ExperienceOrbs.h"
#include "../../LBNet/Server/Server.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <set>

using namespace std;

namespace experience {

namespace {
mt19937& rng() { static mt19937 r{random_device{}()}; return r; }
int randomIn(int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng()); }
}

int pointsForLevel(int level) {
    if (level < 0) level = 0;
    if (level <= 15) return 2 * level + 7;
    if (level <= 30) return 5 * level - 38;
    return 9 * level - 158;
}

int totalAtLevel(int level) {
    if (level <= 0) return 0;
    const int64_t l = level;
    int64_t t;
    if (l <= 16) t = l * l + 6 * l;
    else if (l <= 31) t = (5 * l * l - 81 * l + 720) / 2;           // 2.5 l^2 - 40.5 l + 360
    else t = (9 * l * l - 325 * l + 4440) / 2;                       // 4.5 l^2 - 162.5 l + 2220
    return t > INT32_MAX ? INT32_MAX : int(t);
}

int total(int level, int points) {
    const int64_t t = int64_t(totalAtLevel(level)) + points;
    return t > INT32_MAX ? INT32_MAX : int(t);
}

void setFromTotal(int tot, int& level, int& points) {
    if (tot < 0) tot = 0;
    int lo = 0, hi = kMaxLevel;
    while (lo < hi) {                                                // largest level whose start is <= tot
        const int mid = (lo + hi + 1) / 2;
        if (totalAtLevel(mid) <= tot) lo = mid; else hi = mid - 1;
    }
    level = lo;
    points = tot - totalAtLevel(lo);
}

float progress(const ClientState& s) {
    const int need = pointsForLevel(s.xpLevel);
    if (need <= 0) return 0.0f;
    const float p = float(s.xpPoints) / float(need);
    return p < 0.0f ? 0.0f : (p > 0.9999f ? 0.9999f : p);
}

void sanitize(ClientState& s) {
    if (s.xpLevel < 0 || s.xpLevel > kMaxLevel || s.xpPoints < 0) {
        cout << "[Experience] " << s.displayName << " had an impossible level/points (" << s.xpLevel << "/" << s.xpPoints << ") -- reset\n";
        s.xpLevel = 0; s.xpPoints = 0;
        return;
    }
    if (s.xpPoints >= pointsForLevel(s.xpLevel)) setFromTotal(total(s.xpLevel, s.xpPoints), s.xpLevel, s.xpPoints);
}

void sync(ClientState& s, bool force) {
    const float p = progress(s);
    if (!force && s.xpSentLevel == s.xpLevel && fabsf(s.xpSentProgress - p) < 0.0005f) return;
    sendUpdateAttributesExperience(serverSocket, s.addr, s, s.xpLevel, p);
    flushGamePackets(serverSocket, s.addr, s);
    s.xpSentLevel = s.xpLevel;
    s.xpSentProgress = p;
}

void add(ClientState& s, int points) {
    if (points == 0) return;
    const int64_t t = int64_t(total(s.xpLevel, s.xpPoints)) + points;
    setFromTotal(t < 0 ? 0 : (t > INT32_MAX ? INT32_MAX : int(t)), s.xpLevel, s.xpPoints);
    if (s.xpLevel > kMaxLevel) { s.xpLevel = kMaxLevel; s.xpPoints = 0; }
    sync(s, false);
}

bool spendLevels(ClientState& s, int levels) {
    if (levels < 0 || s.xpLevel < levels) return false;
    s.xpLevel -= levels;
    sync(s, false);
    return true;
}

void setLevels(ClientState& s, int level) {
    s.xpLevel = level < 0 ? 0 : (level > kMaxLevel ? kMaxLevel : level);
    if (s.xpPoints >= pointsForLevel(s.xpLevel)) s.xpPoints = 0;
    sync(s, false);
}

// ---------------------------------------------------------------------------------------------- sources
int blockBreakPoints(const string& blockName) {
    string n = blockName.rfind("minecraft:", 0) == 0 ? blockName.substr(10) : blockName;
    if (n.rfind("lit_", 0) == 0) n = n.substr(4);                    // lit redstone ore
    if (n.rfind("deepslate_", 0) == 0) n = n.substr(10);
    if (n == "coal_ore") return randomIn(0, 2);
    if (n == "nether_gold_ore") return randomIn(0, 1);
    if (n == "lapis_ore" || n == "quartz_ore") return randomIn(2, 5);
    if (n == "redstone_ore") return randomIn(1, 5);
    if (n == "diamond_ore" || n == "emerald_ore") return randomIn(3, 7);
    if (n == "mob_spawner" || n == "monster_spawner") return randomIn(15, 43);
    if (n == "sculk" ) return 1;
    if (n == "sculk_sensor" || n == "calibrated_sculk_sensor" || n == "sculk_shrieker" || n == "sculk_catalyst") return 5;
    // An ore this table does not know (a newer game version): no XP, but say so once so it can be added.
    static set<string> warned;
    if (n.size() > 4 && n.compare(n.size() - 4, 4, "_ore") == 0 && n != "iron_ore" && n != "gold_ore" && n != "copper_ore" &&
        n != "ancient_debris" && warned.insert(n).second)
        cout << "[Experience] " << blockName << " is an ore with no XP value in Experience.cpp -- it gives none\n";
    return 0;
}

void onBlockBroken(const string& blockName, int dimension, int32_t x, int32_t y, int32_t z) {
    const int pts = blockBreakPoints(blockName);
    if (pts > 0) orbs::spawn(dimension, x + 0.5f, y + 0.5f, z + 0.5f, pts);
}

int roundedPoints(float xp) {
    if (!(xp > 0.0f) || !isfinite(xp)) return 0;
    int whole = int(floorf(xp));
    const float frac = xp - float(whole);
    if (frac > 0.0f && uniform_real_distribution<float>(0.0f, 1.0f)(rng()) < frac) whole++;
    return whole;
}

void onDeath(ClientState& s, bool keep) {
    if (keep) return;
    const int drop = min(s.xpLevel * 7, 100);
    if (drop > 0) orbs::spawn(s.dimension, s.posX, s.posY - 1.0f, s.posZ, drop);
    s.xpLevel = 0; s.xpPoints = 0;
    sync(s, true);
}

}  // namespace experience
