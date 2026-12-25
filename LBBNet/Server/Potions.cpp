#include "Potions.h"

using namespace std;

namespace potions {

const vector<Mix>& mixes() {
    static const vector<Mix> m = {
        // water (0)
        {0, "minecraft:nether_wart", 4},              {0, "minecraft:glowstone_dust", 3},
        {0, "minecraft:redstone", 2},                 {0, "minecraft:fermented_spider_eye", 34},
        {0, "minecraft:sugar", 1},                    {0, "minecraft:rabbit_foot", 1},
        {0, "minecraft:glistering_melon_slice", 1},   {0, "minecraft:spider_eye", 1},
        {0, "minecraft:ghast_tear", 1},               {0, "minecraft:blaze_powder", 1},
        {0, "minecraft:magma_cream", 1},
        // awkward (4) -> effects
        {4, "minecraft:golden_carrot", 5},            {4, "minecraft:rabbit_foot", 9},
        {4, "minecraft:magma_cream", 12},             {4, "minecraft:sugar", 14},
        {4, "minecraft:pufferfish", 19},              {4, "minecraft:glistering_melon_slice", 21},
        {4, "minecraft:spider_eye", 25},              {4, "minecraft:ghast_tear", 28},
        {4, "minecraft:blaze_powder", 31},            {4, "minecraft:turtle_helmet", 37},
        {4, "minecraft:phantom_membrane", 40},        {4, "minecraft:breeze_rod", 43},
        {4, "minecraft:web", 44},                     {4, "minecraft:slime", 45},       // "slime" is the slime block
        {4, "minecraft:stone", 46},
        // redstone: longer
        {5, "minecraft:redstone", 6},                 {7, "minecraft:redstone", 8},
        {9, "minecraft:redstone", 10},                {12, "minecraft:redstone", 13},
        {14, "minecraft:redstone", 15},               {17, "minecraft:redstone", 18},
        {19, "minecraft:redstone", 20},               {25, "minecraft:redstone", 26},
        {28, "minecraft:redstone", 29},               {31, "minecraft:redstone", 32},
        {34, "minecraft:redstone", 35},               {37, "minecraft:redstone", 38},
        {40, "minecraft:redstone", 41},
        // glowstone: stronger
        {9, "minecraft:glowstone_dust", 11},          {14, "minecraft:glowstone_dust", 16},
        {17, "minecraft:glowstone_dust", 42},         {21, "minecraft:glowstone_dust", 22},
        {23, "minecraft:glowstone_dust", 24},         {25, "minecraft:glowstone_dust", 27},
        {28, "minecraft:glowstone_dust", 30},         {31, "minecraft:glowstone_dust", 33},
        {37, "minecraft:glowstone_dust", 39},
        // fermented spider eye: corrupted
        {5, "minecraft:fermented_spider_eye", 7},     {6, "minecraft:fermented_spider_eye", 8},
        {9, "minecraft:fermented_spider_eye", 17},    {10, "minecraft:fermented_spider_eye", 18},
        {14, "minecraft:fermented_spider_eye", 17},   {15, "minecraft:fermented_spider_eye", 18},
        {21, "minecraft:fermented_spider_eye", 23},   {22, "minecraft:fermented_spider_eye", 24},
        {25, "minecraft:fermented_spider_eye", 23},   {26, "minecraft:fermented_spider_eye", 23},
        {27, "minecraft:fermented_spider_eye", 24},
    };
    return m;
}

const vector<Container>& containers() {
    static const vector<Container> c = {
        {"minecraft:potion", "minecraft:gunpowder", "minecraft:splash_potion"},
        {"minecraft:splash_potion", "minecraft:dragon_breath", "minecraft:lingering_potion"},
    };
    return c;
}

bool isBottle(const string& n) { return n == "minecraft:potion" || n == "minecraft:splash_potion" || n == "minecraft:lingering_potion"; }

bool isIngredient(const string& n) {
    for (const Mix& m : mixes()) if (n == m.reagent) return true;
    for (const Container& c : containers()) if (n == c.reagent) return true;
    return false;
}

bool brew(const string& ingredient, const string& bottle, uint32_t aux, string& outName, uint32_t& outAux) {
    if (!isBottle(bottle)) return false;
    for (const Container& c : containers())
        if (bottle == c.from && ingredient == c.reagent) { outName = c.to; outAux = aux; return true; }
    for (const Mix& m : mixes())
        if (aux == m.from && ingredient == m.reagent) { outName = bottle; outAux = m.to; return true; }
    return false;
}

}  // namespace potions
