#!/usr/bin/env python3
"""Generates LBBNet/Server/RecipeData.cpp (the crafting recipe table).

Run from the project root:   python3 tools/gen_recipes.py
Every item name is checked against the server's own item tables (ItemLookupData.cpp = registry, CreativeItemData.cpp =
the names the client shows). A recipe naming an item that does not exist is dropped and reported, never emitted.
Edit the recipes here, not in RecipeData.cpp.

Ingredient syntax: "name" (any aux 0), "name@3" (aux 3), "name@*" (any aux), "#minecraft:planks" (item tag), " " = empty cell.
"""
import re, sys, binascii, struct

ROOT = __file__.rsplit('/', 2)[0] if '/' in __file__ else '.'
reg = set(n[10:] for n in re.findall(r'\{"(minecraft:[a-z0-9_]+)"', open(f'{ROOT}/LBBNet/Packets/ItemLookupData.cpp').read()))
cre = set(n[10:] for n in re.findall(r'\{"(minecraft:[a-z0-9_]+)"', open(f'{ROOT}/LBBNet/Packets/CreativeItemData.cpp').read()))

W = ["white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray", "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"]
D = {c: 15 - i for i, c in enumerate(W)}       # banner / firework / dye-damage order: black 0 ... white 15
OVERWORLD = ["oak", "spruce", "birch", "jungle", "acacia", "dark_oak", "mangrove", "cherry", "pale_oak"]
NETHER = ["crimson", "warped"]

R = []            # (id, kind, w, h, [ings], out, count, aux, nbt_bytes, flags)
dropped = []

def ing_ok(t):
    if t == ' ' or t.startswith('#'): return True
    return t.split('@')[0] in reg

def add(rid, kind, w, h, ings, out, n, aux, nbt, flags):
    bad = [t for t in ings if not ing_ok(t)] + ([out] if out not in reg else [])
    if bad:
        dropped.append((rid, bad)); return
    R.append((rid, kind, w, h, ings, out, n, aux, nbt or b'', flags))

def shaped(rid, rows, key, out, n=1, aux=0, nbt=None, flags=''):
    h, w = len(rows), max(len(r) for r in rows)
    ings = []
    for r in rows:
        for ch in r.ljust(w): ings.append(' ' if ch == ' ' else key[ch])
    add(rid, 'h', w, h, ings, out, n, aux, nbt, flags)

def shapeless(rid, ings, out, n=1, aux=0, nbt=None, flags=''):
    add(rid, 'l', 0, 0, list(ings), out, n, aux, nbt, flags)

# ---- little-endian NBT helpers (item user data) ----
def nstr(s): b = s.encode(); return struct.pack('<H', len(b)) + b
def tag(t, name, payload): return bytes([t]) + nstr(name) + payload
def compound(fields): return bytes([10]) + nstr('') + b''.join(fields) + b'\x00'
def nbt_color(argb): return compound([tag(3, 'customColor', struct.pack('<i', argb))])
def nbt_flight(f):
    fw = tag(10, 'Fireworks', tag(9, 'Explosions', bytes([10]) + struct.pack('<i', 0)) + tag(1, 'Flight', bytes([f])) + b'\x00')
    return compound([fw])

P = '#minecraft:planks'
STICK = 'stick'

# ============================================================ wood
def wood_set(w, nether=False):
    pl = f'{w}_planks'
    if nether:
        logs = [f'{w}_stem', f'stripped_{w}_stem', f'{w}_hyphae', f'stripped_{w}_hyphae']
        stripped = f'stripped_{w}_stem'; log = f'{w}_stem'; wood = f'{w}_hyphae'; swood = f'stripped_{w}_hyphae'; slog = f'stripped_{w}_stem'
    else:
        logs = [f'{w}_log', f'stripped_{w}_log', f'{w}_wood', f'stripped_{w}_wood']
        log = f'{w}_log'; slog = f'stripped_{w}_log'; wood = f'{w}_wood'; swood = f'stripped_{w}_wood'
    for l in logs: shapeless(f'{pl}_from_{l}', [l], pl, 4)
    shaped(f'{wood}_from_log', ['LL', 'LL'], {'L': log}, wood, 3)
    shaped(f'{swood}_from_log', ['LL', 'LL'], {'L': slog}, swood, 3)
    door = 'wooden_door' if w == 'oak' else f'{w}_door'
    trap = 'trapdoor' if w == 'oak' else f'{w}_trapdoor'
    btn = 'wooden_button' if w == 'oak' else f'{w}_button'
    plate = 'wooden_pressure_plate' if w == 'oak' else f'{w}_pressure_plate'
    gate = 'fence_gate' if w == 'oak' else f'{w}_fence_gate'
    p = {'P': pl, 'S': STICK}
    shaped(f'{w}_stairs', ['P  ', 'PP ', 'PPP'], p, f'{w}_stairs', 4)
    shaped(f'{w}_slab', ['PPP'], p, f'{w}_slab', 6)
    shaped(f'{w}_fence', ['PSP', 'PSP'], p, f'{w}_fence', 3)
    shaped(f'{w}_fence_gate', ['SPS', 'SPS'], p, gate, 1)
    shaped(f'{w}_door', ['PP', 'PP', 'PP'], p, door, 3)
    shaped(f'{w}_trapdoor', ['PPP', 'PPP'], p, trap, 2)
    shapeless(f'{w}_button', [pl], btn)
    shaped(f'{w}_pressure_plate', ['PP'], p, plate)
    shaped(f'{w}_sign', ['PPP', 'PPP', ' S '], p, f'{w}_sign', 3)
    shaped(f'{w}_hanging_sign', ['C C', 'LLL', 'LLL'], {'C': 'iron_chain', 'L': slog}, f'{w}_hanging_sign', 6)
    shaped(f'{w}_shelf', ['LLL', '   ', 'LLL'], {'L': slog}, f'{w}_shelf', 6)
    if not nether:
        shaped(f'{w}_boat', ['P P', 'PPP'], p, f'{w}_boat')
        shapeless(f'{w}_chest_boat', [f'{w}_boat', 'chest'], f'{w}_chest_boat')

for w in OVERWORLD: wood_set(w)
for w in NETHER: wood_set(w, True)

# bamboo
shapeless('bamboo_planks_from_block', ['bamboo_block'], 'bamboo_planks', 2)
shapeless('bamboo_planks_from_stripped_block', ['stripped_bamboo_block'], 'bamboo_planks', 2)
shaped('bamboo_block', ['BBB', 'BBB', 'BBB'], {'B': 'bamboo'}, 'bamboo_block')
shaped('bamboo_mosaic', ['S', 'S'], {'S': 'bamboo_slab'}, 'bamboo_mosaic')
shaped('bamboo_mosaic_stairs', ['P  ', 'PP ', 'PPP'], {'P': 'bamboo_mosaic'}, 'bamboo_mosaic_stairs', 4)
shaped('bamboo_mosaic_slab', ['PPP'], {'P': 'bamboo_mosaic'}, 'bamboo_mosaic_slab', 6)
bp = {'P': 'bamboo_planks', 'S': STICK}
for rid, rows, out, n in [('bamboo_stairs', ['P  ', 'PP ', 'PPP'], 'bamboo_stairs', 4), ('bamboo_slab', ['PPP'], 'bamboo_slab', 6),
                          ('bamboo_fence', ['PSP', 'PSP'], 'bamboo_fence', 3), ('bamboo_fence_gate', ['SPS', 'SPS'], 'bamboo_fence_gate', 1),
                          ('bamboo_door', ['PP', 'PP', 'PP'], 'bamboo_door', 3), ('bamboo_trapdoor', ['PPP', 'PPP'], 'bamboo_trapdoor', 2),
                          ('bamboo_pressure_plate', ['PP'], 'bamboo_pressure_plate', 1), ('bamboo_sign', ['PPP', 'PPP', ' S '], 'bamboo_sign', 3),
                          ('bamboo_raft', ['P P', 'PPP'], 'bamboo_raft', 1)]:
    shaped(rid, rows, bp, out, n)
shapeless('bamboo_button', ['bamboo_planks'], 'bamboo_button')
shaped('bamboo_hanging_sign', ['C C', 'LLL', 'LLL'], {'C': 'iron_chain', 'L': 'stripped_bamboo_block'}, 'bamboo_hanging_sign', 6)
shaped('bamboo_shelf', ['LLL', '   ', 'LLL'], {'L': 'stripped_bamboo_block'}, 'bamboo_shelf', 6)
shapeless('bamboo_chest_raft', ['bamboo_raft', 'chest'], 'bamboo_chest_raft')
shaped('scaffolding', ['BSB', 'B B', 'B B'], {'B': 'bamboo', 'S': 'string'}, 'scaffolding', 6)
shaped('stick_from_bamboo', ['B', 'B'], {'B': 'bamboo'}, 'stick', 1)

# ---- planks-tag items
shaped('stick', ['P', 'P'], {'P': P}, 'stick', 4)
shaped('crafting_table', ['PP', 'PP'], {'P': P}, 'crafting_table')
shaped('chest', ['PPP', 'P P', 'PPP'], {'P': P}, 'chest')
shapeless('trapped_chest', ['chest', 'tripwire_hook'], 'trapped_chest')
shaped('barrel', ['PSP', 'P P', 'PSP'], {'P': P, 'S': '#minecraft:wooden_slabs'}, 'barrel')
shaped('bowl', ['P P', ' P '], {'P': P}, 'bowl', 4)
shaped('ladder', ['S S', 'SSS', 'S S'], {'S': STICK}, 'ladder', 3)
shaped('jukebox', ['PPP', 'PDP', 'PPP'], {'P': P, 'D': 'diamond'}, 'jukebox')
shaped('noteblock', ['PPP', 'PRP', 'PPP'], {'P': P, 'R': 'redstone'}, 'noteblock')
shaped('bookshelf', ['PPP', 'BBB', 'PPP'], {'P': P, 'B': 'book'}, 'bookshelf')
shaped('lectern', ['SSS', ' B ', ' S '], {'S': '#minecraft:wooden_slabs', 'B': 'bookshelf'}, 'lectern')
shaped('composter', ['S S', 'S S', 'SSS'], {'S': '#minecraft:wooden_slabs'}, 'composter')
shaped('loom', ['SS', 'PP'], {'S': 'string', 'P': P}, 'loom')
shaped('fletching_table', ['FF', 'PP', 'PP'], {'F': 'flint', 'P': P}, 'fletching_table')
shaped('smithing_table', ['II', 'PP', 'PP'], {'I': 'iron_ingot', 'P': P}, 'smithing_table')
shaped('cartography_table', ['TT', 'PP', 'PP'], {'T': 'paper', 'P': P}, 'cartography_table')
shaped('grindstone', ['SDS', 'P P'], {'S': STICK, 'D': 'normal_stone_slab', 'P': P}, 'grindstone')
shaped('stonecutter', [' I ', 'SSS'], {'I': 'iron_ingot', 'S': 'stone'}, 'stonecutter_block')
shaped('campfire', [' S ', 'SCS', 'LLL'], {'S': STICK, 'C': '#minecraft:coals', 'L': '#minecraft:logs_that_burn'}, 'campfire')
shaped('soul_campfire', [' S ', 'SCS', 'LLL'], {'S': STICK, 'C': '#minecraft:soul_fire_base_blocks', 'L': '#minecraft:logs_that_burn'}, 'soul_campfire')
shaped('smoker', [' L ', 'LFL', ' L '], {'L': '#minecraft:logs', 'F': 'furnace'}, 'smoker')
shaped('furnace', ['SSS', 'S S', 'SSS'], {'S': '#minecraft:stone_crafting_materials'}, 'furnace')
shaped('blast_furnace', ['III', 'IFI', 'SSS'], {'I': 'iron_ingot', 'F': 'furnace', 'S': 'smooth_stone'}, 'blast_furnace')
shaped('painting', ['SSS', 'SWS', 'SSS'], {'S': STICK, 'W': '#minecraft:wool'}, 'painting')
shaped('item_frame', ['SSS', 'SLS', 'SSS'], {'S': STICK, 'L': 'leather'}, 'frame')
shapeless('glow_item_frame', ['frame', 'glow_ink_sac'], 'glow_frame')
shaped('armor_stand', ['SSS', ' S ', 'SDS'], {'S': STICK, 'D': 'normal_stone_slab'}, 'armor_stand')

# ---- tools & weapons
mats = [('wooden', P), ('stone', '#minecraft:stone_tool_materials'), ('iron', 'iron_ingot'), ('golden', 'gold_ingot'), ('diamond', 'diamond'), ('copper', 'copper_ingot')]
for m, i in mats:
    k = {'M': i, 'S': STICK}
    shaped(f'{m}_pickaxe', ['MMM', ' S ', ' S '], k, f'{m}_pickaxe')
    shaped(f'{m}_axe', ['MM', 'MS', ' S'], k, f'{m}_axe')
    shaped(f'{m}_shovel', ['M', 'S', 'S'], k, f'{m}_shovel')
    shaped(f'{m}_hoe', ['MM', ' S', ' S'], k, f'{m}_hoe')
    shaped(f'{m}_sword', ['M', 'M', 'S'], k, f'{m}_sword')
shaped('shears', [' I', 'I '], {'I': 'iron_ingot'}, 'shears')
shaped('flint_and_steel', ['I ', ' F'], {'I': 'iron_ingot', 'F': 'flint'}, 'flint_and_steel')
shaped('fishing_rod', ['  S', ' ST', 'S T'], {'S': STICK, 'T': 'string'}, 'fishing_rod')
shaped('carrot_on_a_stick', ['R ', ' C'], {'R': 'fishing_rod', 'C': 'carrot'}, 'carrot_on_a_stick')
shaped('warped_fungus_on_a_stick', ['R ', ' C'], {'R': 'fishing_rod', 'C': 'warped_fungus'}, 'warped_fungus_on_a_stick')
shaped('bow', [' ST', 'S T', ' ST'], {'S': STICK, 'T': 'string'}, 'bow')
shaped('crossbow', ['SIS', 'TVT', ' S '], {'S': STICK, 'I': 'iron_ingot', 'T': 'string', 'V': 'tripwire_hook'}, 'crossbow')
shaped('arrow', ['F', 'S', 'T'], {'F': 'flint', 'S': STICK, 'T': 'feather'}, 'arrow', 4)
shaped('shield', ['PIP', 'PPP', ' P '], {'P': P, 'I': 'iron_ingot'}, 'shield')
shaped('spyglass', ['A', 'C', 'C'], {'A': 'amethyst_shard', 'C': 'copper_ingot'}, 'spyglass')
shaped('compass', [' I ', 'IRI', ' I '], {'I': 'iron_ingot', 'R': 'redstone'}, 'compass')
shaped('recovery_compass', ['EEE', 'ECE', 'EEE'], {'E': 'echo_shard', 'C': 'compass'}, 'recovery_compass')
shaped('clock', [' G ', 'GRG', ' G '], {'G': 'gold_ingot', 'R': 'redstone'}, 'clock')
shaped('lead', ['SS ', 'SB ', '  S'], {'S': 'string', 'B': 'slime_ball'}, 'lead', 2)
shaped('brush', ['F', 'C', 'S'], {'F': 'feather', 'C': 'copper_ingot', 'S': STICK}, 'brush')
shaped('bucket', ['I I', ' I '], {'I': 'iron_ingot'}, 'bucket')

# ---- armor
for m, i, names in [('leather', 'leather', None), ('chainmail', 'iron_nugget', None), ('iron', 'iron_ingot', None), ('golden', 'gold_ingot', None),
                    ('diamond', 'diamond', None), ('copper', 'copper_ingot', None)]:
    if m == 'chainmail': continue          # chainmail armor is not craftable
    k = {'M': i}
    shaped(f'{m}_helmet', ['MMM', 'M M'], k, f'{m}_helmet')
    shaped(f'{m}_chestplate', ['M M', 'MMM', 'MMM'], k, f'{m}_chestplate')
    shaped(f'{m}_leggings', ['MMM', 'M M', 'M M'], k, f'{m}_leggings')
    shaped(f'{m}_boots', ['M M', 'M M'], k, f'{m}_boots')
shaped('turtle_helmet', ['SSS', 'S S'], {'S': 'turtle_scute'}, 'turtle_helmet')
shaped('wolf_armor', ['S  ', 'SSS', 'S S'], {'S': 'armadillo_scute'}, 'wolf_armor')

# ============================================================ colours
for c in W:
    dye = f'{c}_dye'
    shaped(f'{c}_carpet', ['WW'], {'W': f'{c}_wool'}, f'{c}_carpet', 3)
    shaped(f'{c}_bed', ['WWW', 'PPP'], {'W': f'{c}_wool', 'P': P}, 'bed', 1, W.index(c))
    shaped(f'{c}_banner', ['WWW', 'WWW', ' S '], {'W': f'{c}_wool', 'S': STICK}, 'banner', 1, D[c])
    shapeless(f'{c}_bed_dyed', ['bed@*', dye], 'bed', 1, W.index(c)) if c != 'white' else None
    shapeless(f'{c}_banner_dyed', ['banner@*', dye], 'banner', 1, D[c]) if c != 'white' else None
    if c != 'white':
        shapeless(f'{c}_wool_dyed', ['white_wool', dye], f'{c}_wool')
        shapeless(f'{c}_candle_dyed', ['candle', dye], f'{c}_candle')
        shaped(f'{c}_carpet_dyed', ['CCC', 'CDC', 'CCC'], {'C': 'white_carpet', 'D': dye}, f'{c}_carpet', 8)
        shaped(f'{c}_terracotta_dyed', ['TTT', 'TDT', 'TTT'], {'T': 'hardened_clay', 'D': dye}, f'{c}_terracotta', 8)
        shaped(f'{c}_stained_glass_dyed', ['GGG', 'GDG', 'GGG'], {'G': 'glass', 'D': dye}, f'{c}_stained_glass', 8)
        shaped(f'{c}_stained_glass_pane_dyed', ['GGG', 'GDG', 'GGG'], {'G': 'glass_pane', 'D': dye}, f'{c}_stained_glass_pane', 8)
    else:
        shaped('white_terracotta_dyed', ['TTT', 'TDT', 'TTT'], {'T': 'hardened_clay', 'D': dye}, 'white_terracotta', 8)
        shaped('white_stained_glass_dyed', ['GGG', 'GDG', 'GGG'], {'G': 'glass', 'D': dye}, 'white_stained_glass', 8)
        shaped('white_stained_glass_pane_dyed', ['GGG', 'GDG', 'GGG'], {'G': 'glass_pane', 'D': dye}, 'white_stained_glass_pane', 8)
    shaped(f'{c}_stained_glass_pane', ['GGG', 'GGG'], {'G': f'{c}_stained_glass'}, f'{c}_stained_glass_pane', 16)
    shapeless(f'{c}_concrete_powder', [dye, '#minecraft:sand', '#minecraft:sand', '#minecraft:sand', '#minecraft:sand', 'gravel', 'gravel', 'gravel', 'gravel'], f'{c}_concrete_powder', 8)
    shapeless(f'{c}_shulker_box_dyed', ['#minecraft:shulker_boxes', dye], f'{c}_shulker_box', 1, 0, None, 'N')
    shapeless(f'{c}_bundle_dyed', ['#minecraft:bundles', dye], f'{c}_bundle', 1, 0, None, 'N')
    shapeless(f'{c}_harness_dyed', ['#minecraft:harnesses', dye], f'{c}_harness', 1, 0, None, 'N')
shaped('white_wool', ['SS', 'SS'], {'S': 'string'}, 'white_wool')
shaped('glass_pane', ['GGG', 'GGG'], {'G': 'glass'}, 'glass_pane', 16)
shaped('iron_bars', ['III', 'III'], {'I': 'iron_ingot'}, 'iron_bars', 16)
shaped('candle', ['S', 'H'], {'S': 'string', 'H': 'honeycomb'}, 'candle')
shaped('undyed_shulker_box', ['S', 'C', 'S'], {'S': 'shulker_shell', 'C': 'chest'}, 'undyed_shulker_box')
shaped('bundle', ['S', 'L'], {'S': 'string', 'L': 'leather'}, 'bundle')
shaped('white_harness', ['LLL', 'GLG'], {'L': 'leather', 'G': 'glass'}, 'white_harness')

# ---- dyes
def dye(out, ings, n=1, rid=None): shapeless(rid or f'{out}_{"_".join(i.split(":")[-1] for i in ings)}', ings, out, n)
for f, o, n in [('poppy', 'red_dye', 1), ('red_tulip', 'red_dye', 1), ('rose_bush', 'red_dye', 2), ('beetroot', 'red_dye', 1),
                ('orange_tulip', 'orange_dye', 1), ('torchflower', 'orange_dye', 1), ('open_eyeblossom', 'orange_dye', 1),
                ('dandelion', 'yellow_dye', 1), ('sunflower', 'yellow_dye', 2), ('wildflowers', 'yellow_dye', 1),
                ('allium', 'magenta_dye', 1), ('lilac', 'magenta_dye', 2), ('blue_orchid', 'light_blue_dye', 1),
                ('pink_tulip', 'pink_dye', 1), ('peony', 'pink_dye', 2), ('pink_petals', 'pink_dye', 1), ('cactus_flower', 'pink_dye', 1),
                ('azure_bluet', 'light_gray_dye', 1), ('oxeye_daisy', 'light_gray_dye', 1), ('white_tulip', 'light_gray_dye', 1),
                ('closed_eyeblossom', 'gray_dye', 1), ('lily_of_the_valley', 'white_dye', 1), ('bone_meal', 'white_dye', 1),
                ('cornflower', 'blue_dye', 1), ('lapis_lazuli', 'blue_dye', 1), ('ink_sac', 'black_dye', 1), ('wither_rose', 'black_dye', 1),
                ('cocoa_beans', 'brown_dye', 1)]:
    shapeless(f'{o}_from_{f}', [f], o, n)
for o, a, b, n in [('orange_dye', 'red_dye', 'yellow_dye', 2), ('pink_dye', 'red_dye', 'white_dye', 2), ('lime_dye', 'green_dye', 'white_dye', 2),
                   ('light_blue_dye', 'blue_dye', 'white_dye', 2), ('gray_dye', 'black_dye', 'white_dye', 2), ('light_gray_dye', 'gray_dye', 'white_dye', 2),
                   ('cyan_dye', 'blue_dye', 'green_dye', 2), ('purple_dye', 'blue_dye', 'red_dye', 2), ('magenta_dye', 'purple_dye', 'pink_dye', 2)]:
    shapeless(f'{o}_from_{a}_{b}', [a, b], o, n)
shapeless('magenta_dye_from_blue_red_pink', ['blue_dye', 'red_dye', 'pink_dye'], 'magenta_dye', 2)
shapeless('magenta_dye_from_blue_red_white', ['blue_dye', 'red_dye', 'red_dye', 'white_dye'], 'magenta_dye', 4)
shapeless('light_gray_dye_from_black_white_white', ['black_dye', 'white_dye', 'white_dye'], 'light_gray_dye', 3)
shapeless('bone_meal', ['bone'], 'bone_meal', 3)
shapeless('bone_meal_from_block', ['bone_block'], 'bone_meal', 9)
shaped('bone_block', ['BBB', 'BBB', 'BBB'], {'B': 'bone_meal'}, 'bone_block')

# ============================================================ building blocks
def block9(rid, ing, out, n=1): shaped(rid, ['III', 'III', 'III'], {'I': ing}, out, n)
def unblock(rid, ing, out, n=9): shapeless(rid, [ing], out, n)
for blk, it in [('iron_block', 'iron_ingot'), ('gold_block', 'gold_ingot'), ('diamond_block', 'diamond'), ('emerald_block', 'emerald'), ('lapis_block', 'lapis_lazuli'),
                ('redstone_block', 'redstone'), ('coal_block', 'coal'), ('netherite_block', 'netherite_ingot'), ('copper_block', 'copper_ingot'),
                ('raw_iron_block', 'raw_iron'), ('raw_gold_block', 'raw_gold'), ('raw_copper_block', 'raw_copper'), ('hay_block', 'wheat'),
                ('slime', 'slime_ball'), ('honey_block', 'honey_bottle'), ('dried_kelp_block', 'dried_kelp'), ('amethyst_block', 'amethyst_shard'),
                ('resin_block', 'resin_clump'), ('bone_block', 'bone_meal'), ('wheat_hay', 'wheat')]:
    if blk == 'wheat_hay': continue
    if blk == 'honey_block':
        shaped(blk, ['HH', 'HH'], {'H': 'honey_bottle'}, blk); continue
    if blk == 'amethyst_block':
        shaped(blk, ['AA', 'AA'], {'A': 'amethyst_shard'}, blk); continue
    if blk == 'bone_block': continue
    block9(blk, it, blk)
for blk, it, n in [('iron_block', 'iron_ingot', 9), ('gold_block', 'gold_ingot', 9), ('diamond_block', 'diamond', 9), ('emerald_block', 'emerald', 9), ('lapis_block', 'lapis_lazuli', 9),
                   ('redstone_block', 'redstone', 9), ('coal_block', 'coal', 9), ('netherite_block', 'netherite_ingot', 9), ('copper_block', 'copper_ingot', 9),
                   ('raw_iron_block', 'raw_iron', 9), ('raw_gold_block', 'raw_gold', 9), ('raw_copper_block', 'raw_copper', 9), ('hay_block', 'wheat', 9),
                   ('slime', 'slime_ball', 9), ('dried_kelp_block', 'dried_kelp', 9), ('resin_block', 'resin_clump', 9)]:
    shapeless(f'{it}_from_{blk}', [blk], it, n)
for it, nug in [('iron_ingot', 'iron_nugget'), ('gold_ingot', 'gold_nugget'), ('copper_ingot', 'copper_nugget')]:
    block9(f'{it}_from_nuggets', nug, it)
    shapeless(f'{nug}_from_ingot', [it], nug, 9)
shapeless('netherite_ingot', ['netherite_scrap'] * 4 + ['gold_ingot'] * 4, 'netherite_ingot')
shaped('quartz_block', ['QQ', 'QQ'], {'Q': 'quartz'}, 'quartz_block')
shaped('glowstone', ['GG', 'GG'], {'G': 'glowstone_dust'}, 'glowstone')
shaped('snow_block', ['SS', 'SS'], {'S': 'snowball'}, 'snow')
shaped('snow_layer', ['SSS'], {'S': 'snow'}, 'snow_layer', 6)
shaped('clay', ['CC', 'CC'], {'C': 'clay_ball'}, 'clay')
shaped('brick_block', ['BB', 'BB'], {'B': 'brick'}, 'brick_block')
shaped('nether_brick', ['BB', 'BB'], {'B': 'netherbrick'}, 'nether_brick')
shaped('red_nether_brick', ['NB', 'BN'], {'N': 'nether_wart', 'B': 'netherbrick'}, 'red_nether_brick')
shaped('nether_wart_block', ['WWW', 'WWW', 'WWW'], {'W': 'nether_wart'}, 'nether_wart_block')
shaped('magma', ['MM', 'MM'], {'M': 'magma_cream'}, 'magma')
shaped('sandstone', ['SS', 'SS'], {'S': 'sand'}, 'sandstone')
shaped('red_sandstone', ['SS', 'SS'], {'S': 'red_sand'}, 'red_sandstone')
shaped('cut_sandstone', ['SS', 'SS'], {'S': 'sandstone'}, 'cut_sandstone', 4)
shaped('cut_red_sandstone', ['SS', 'SS'], {'S': 'red_sandstone'}, 'cut_red_sandstone', 4)
shaped('chiseled_sandstone', ['S', 'S'], {'S': 'sandstone_slab'}, 'chiseled_sandstone')
shaped('chiseled_red_sandstone', ['S', 'S'], {'S': 'red_sandstone_slab'}, 'chiseled_red_sandstone')
shaped('stone_bricks', ['SS', 'SS'], {'S': 'stone'}, 'stone_bricks', 4)
shaped('chiseled_stone_bricks', ['S', 'S'], {'S': 'stone_brick_slab'}, 'chiseled_stone_bricks')
shapeless('mossy_stone_bricks', ['stone_bricks', '#minecraft:moss_sources'], 'mossy_stone_bricks')
shapeless('mossy_cobblestone', ['cobblestone', '#minecraft:moss_sources'], 'mossy_cobblestone')
shaped('polished_andesite', ['AA', 'AA'], {'A': 'andesite'}, 'polished_andesite', 4)
shaped('polished_diorite', ['AA', 'AA'], {'A': 'diorite'}, 'polished_diorite', 4)
shaped('polished_granite', ['AA', 'AA'], {'A': 'granite'}, 'polished_granite', 4)
shaped('diorite', ['CQ', 'QC'], {'C': 'cobblestone', 'Q': 'quartz'}, 'diorite', 2)
shapeless('granite', ['diorite', 'quartz'], 'granite')
shapeless('andesite', ['diorite', 'cobblestone'], 'andesite', 2)
shapeless('coarse_dirt', ['dirt', 'gravel'], 'coarse_dirt', 2) if False else shaped('coarse_dirt', ['DG', 'GD'], {'D': 'dirt', 'G': 'gravel'}, 'coarse_dirt', 4)
shaped('polished_blackstone', ['BB', 'BB'], {'B': 'blackstone'}, 'polished_blackstone', 4)
shaped('polished_blackstone_bricks', ['BB', 'BB'], {'B': 'polished_blackstone'}, 'polished_blackstone_bricks', 4)
shaped('chiseled_polished_blackstone', ['S', 'S'], {'S': 'polished_blackstone_slab'}, 'chiseled_polished_blackstone')
shaped('polished_deepslate', ['DD', 'DD'], {'D': 'cobbled_deepslate'}, 'polished_deepslate', 4)
shaped('deepslate_bricks', ['DD', 'DD'], {'D': 'polished_deepslate'}, 'deepslate_bricks', 4)
shaped('deepslate_tiles', ['DD', 'DD'], {'D': 'deepslate_bricks'}, 'deepslate_tiles', 4)
shaped('chiseled_deepslate', ['S', 'S'], {'S': 'cobbled_deepslate_slab'}, 'chiseled_deepslate')
shaped('polished_tuff', ['TT', 'TT'], {'T': 'tuff'}, 'polished_tuff', 4)
shaped('tuff_bricks', ['TT', 'TT'], {'T': 'polished_tuff'}, 'tuff_bricks', 4)
shaped('chiseled_tuff', ['S', 'S'], {'S': 'tuff_slab'}, 'chiseled_tuff')
shaped('chiseled_tuff_bricks', ['S', 'S'], {'S': 'tuff_brick_slab'}, 'chiseled_tuff_bricks')
shaped('mud_bricks', ['MM', 'MM'], {'M': 'packed_mud'}, 'mud_bricks', 4)
shapeless('packed_mud', ['mud', 'wheat'], 'packed_mud')
shaped('resin_bricks', ['RR', 'RR'], {'R': 'resin_brick'}, 'resin_bricks')
shaped('chiseled_resin_bricks', ['S', 'S'], {'S': 'resin_brick_slab'}, 'chiseled_resin_bricks')
shaped('prismarine', ['SS', 'SS'], {'S': 'prismarine_shard'}, 'prismarine')
shaped('prismarine_bricks', ['SSS', 'SSS', 'SSS'], {'S': 'prismarine_shard'}, 'prismarine_bricks')
shaped('dark_prismarine', ['SSS', 'SIS', 'SSS'], {'S': 'prismarine_shard', 'I': 'black_dye'}, 'dark_prismarine')
shaped('sea_lantern', ['SCS', 'CCC', 'SCS'], {'S': 'prismarine_shard', 'C': 'prismarine_crystals'}, 'sea_lantern')
shaped('purpur_block', ['SS', 'SS'], {'S': 'popped_chorus_fruit'}, 'purpur_block', 4)
shaped('purpur_pillar', ['S', 'S'], {'S': 'purpur_slab'}, 'purpur_pillar')
shaped('end_bricks', ['SS', 'SS'], {'S': 'end_stone'}, 'end_bricks', 4)
shaped('chiseled_quartz_block', ['S', 'S'], {'S': 'quartz_slab'}, 'chiseled_quartz_block')
shaped('quartz_pillar', ['Q', 'Q'], {'Q': 'quartz_block'}, 'quartz_pillar', 2)
shaped('quartz_bricks', ['QQ', 'QQ'], {'Q': 'quartz_block'}, 'quartz_bricks', 4)
shaped('chiseled_copper', ['S', 'S'], {'S': 'cut_copper_slab'}, 'chiseled_copper', 1)
shaped('copper_grate', [' C ', 'C C', ' C '], {'C': 'copper_block'}, 'copper_grate', 4)
shaped('copper_bulb', [' C ', 'CBC', ' R '], {'C': 'copper_block', 'B': 'blaze_rod', 'R': 'redstone'}, 'copper_bulb', 4)
shaped('copper_door', ['CC', 'CC', 'CC'], {'C': 'copper_ingot'}, 'copper_door', 3)
shaped('copper_trapdoor', ['CC', 'CC'], {'C': 'copper_ingot'}, 'copper_trapdoor', 2)
shaped('lightning_rod', ['C', 'C', 'C'], {'C': 'copper_ingot'}, 'lightning_rod')
shaped('copper_lantern', ['NNN', 'NTN', 'NNN'], {'N': 'copper_nugget', 'T': 'copper_torch'}, 'copper_lantern')
shaped('cut_copper', ['CC', 'CC'], {'C': 'copper_block'}, 'cut_copper', 4)
for pre in ['', 'exposed_', 'weathered_', 'oxidized_', 'waxed_', 'waxed_exposed_', 'waxed_weathered_', 'waxed_oxidized_']:
    base = 'copper_block' if pre == '' else pre + 'copper'
    cut = pre + 'cut_copper'
    if pre not in ('',):
        shaped(f'{cut}', ['CC', 'CC'], {'C': base}, cut, 4)
    shaped(f'{cut}_stairs', ['C  ', 'CC ', 'CCC'], {'C': cut}, f'{cut}_stairs', 4)
    shaped(f'{cut}_slab', ['CCC'], {'C': cut}, f'{cut}_slab', 6)
for a in ['', 'exposed_', 'weathered_', 'oxidized_']:
    blk = 'copper_block' if a == '' else a + 'copper'
    cut = a + 'cut_copper'
    shapeless(f'waxed_{blk}', [blk, 'honeycomb'], 'waxed_' + ('copper' if a == '' else a + 'copper'))
    shapeless(f'waxed_{cut}', [cut, 'honeycomb'], 'waxed_' + cut)
    shapeless(f'waxed_{cut}_stairs', [cut + '_stairs', 'honeycomb'], 'waxed_' + cut + '_stairs')
    shapeless(f'waxed_{cut}_slab', [cut + '_slab', 'honeycomb'], 'waxed_' + cut + '_slab')
    for part in ('door', 'trapdoor', 'bulb', 'grate', 'chest', 'golem_statue', 'lantern', 'chain', 'bars'):
        pre2 = '' if a == '' else a
        item = f'{pre2}copper_{part}'
        shapeless(f'waxed_{item}', [item, 'honeycomb'], f'waxed_{item}')
    shapeless(f'waxed_{a}chiseled_copper', [f'{a}chiseled_copper', 'honeycomb'], f'waxed_{a}chiseled_copper')

# stairs / slabs / walls: (stairs, slab, wall, base)
fam = [('cobblestone', 'stone_stairs', 'cobblestone_slab', 'cobblestone_wall'), ('stone', 'normal_stone_stairs', 'normal_stone_slab', None),
       ('stone_bricks', 'stone_brick_stairs', 'stone_brick_slab', 'stone_brick_wall'), ('mossy_cobblestone', 'mossy_cobblestone_stairs', 'mossy_cobblestone_slab', 'mossy_cobblestone_wall'),
       ('mossy_stone_bricks', 'mossy_stone_brick_stairs', 'mossy_stone_brick_slab', 'mossy_stone_brick_wall'), ('andesite', 'andesite_stairs', 'andesite_slab', 'andesite_wall'),
       ('polished_andesite', 'polished_andesite_stairs', 'polished_andesite_slab', None), ('diorite', 'diorite_stairs', 'diorite_slab', 'diorite_wall'),
       ('polished_diorite', 'polished_diorite_stairs', 'polished_diorite_slab', None), ('granite', 'granite_stairs', 'granite_slab', 'granite_wall'),
       ('polished_granite', 'polished_granite_stairs', 'polished_granite_slab', None), ('sandstone', 'sandstone_stairs', 'sandstone_slab', 'sandstone_wall'),
       ('smooth_sandstone', 'smooth_sandstone_stairs', 'smooth_sandstone_slab', None), ('cut_sandstone', None, 'cut_sandstone_slab', None),
       ('red_sandstone', 'red_sandstone_stairs', 'red_sandstone_slab', 'red_sandstone_wall'), ('smooth_red_sandstone', 'smooth_red_sandstone_stairs', 'smooth_red_sandstone_slab', None),
       ('cut_red_sandstone', None, 'cut_red_sandstone_slab', None), ('brick_block', 'brick_stairs', 'brick_slab', 'brick_wall'),
       ('nether_brick', 'nether_brick_stairs', 'nether_brick_slab', 'nether_brick_wall'), ('red_nether_brick', 'red_nether_brick_stairs', 'red_nether_brick_slab', 'red_nether_brick_wall'),
       ('end_bricks', 'end_brick_stairs', 'end_stone_brick_slab', 'end_stone_brick_wall'), ('prismarine', 'prismarine_stairs', 'prismarine_slab', 'prismarine_wall'),
       ('prismarine_bricks', 'prismarine_bricks_stairs', 'prismarine_brick_slab', None), ('dark_prismarine', 'dark_prismarine_stairs', 'dark_prismarine_slab', None),
       ('quartz_block', 'quartz_stairs', 'quartz_slab', None), ('smooth_quartz', 'smooth_quartz_stairs', 'smooth_quartz_slab', None),
       ('purpur_block', 'purpur_stairs', 'purpur_slab', None), ('blackstone', 'blackstone_stairs', 'blackstone_slab', 'blackstone_wall'),
       ('polished_blackstone', 'polished_blackstone_stairs', 'polished_blackstone_slab', 'polished_blackstone_wall'),
       ('polished_blackstone_bricks', 'polished_blackstone_brick_stairs', 'polished_blackstone_brick_slab', 'polished_blackstone_brick_wall'),
       ('cobbled_deepslate', 'cobbled_deepslate_stairs', 'cobbled_deepslate_slab', 'cobbled_deepslate_wall'), ('polished_deepslate', 'polished_deepslate_stairs', 'polished_deepslate_slab', 'polished_deepslate_wall'),
       ('deepslate_bricks', 'deepslate_brick_stairs', 'deepslate_brick_slab', 'deepslate_brick_wall'), ('deepslate_tiles', 'deepslate_tile_stairs', 'deepslate_tile_slab', 'deepslate_tile_wall'),
       ('mud_bricks', 'mud_brick_stairs', 'mud_brick_slab', 'mud_brick_wall'), ('tuff', 'tuff_stairs', 'tuff_slab', 'tuff_wall'), ('polished_tuff', 'polished_tuff_stairs', 'polished_tuff_slab', 'polished_tuff_wall'),
       ('tuff_bricks', 'tuff_brick_stairs', 'tuff_brick_slab', 'tuff_brick_wall'), ('resin_bricks', 'resin_brick_stairs', 'resin_brick_slab', 'resin_brick_wall'),
       ('smooth_stone', None, 'smooth_stone_slab', None)]
for base, st, sl, wl in fam:
    if st: shaped(st, ['B  ', 'BB ', 'BBB'], {'B': base}, st, 4)
    if sl: shaped(sl, ['BBB'], {'B': base}, sl, 6)
    if wl: shaped(wl, ['BBB', 'BBB'], {'B': base}, wl, 6)
# stonecutter-only items stay stonecutter-only.

# ============================================================ redstone & transport
shaped('piston', ['PPP', 'CIC', 'CRC'], {'P': P, 'C': 'cobblestone', 'I': 'iron_ingot', 'R': 'redstone'}, 'piston')
shapeless('sticky_piston', ['piston', 'slime_ball'], 'sticky_piston')
shaped('observer', ['CCC', 'RRQ', 'CCC'], {'C': 'cobblestone', 'R': 'redstone', 'Q': 'quartz'}, 'observer')
shaped('repeater', ['TRT', 'SSS'], {'T': 'redstone_torch', 'R': 'redstone', 'S': 'stone'}, 'repeater')
shaped('comparator', [' T ', 'TQT', 'SSS'], {'T': 'redstone_torch', 'Q': 'quartz', 'S': 'stone'}, 'comparator')
shaped('dispenser', ['CCC', 'CBC', 'CRC'], {'C': 'cobblestone', 'B': 'bow', 'R': 'redstone'}, 'dispenser')
shaped('dropper', ['CCC', 'C C', 'CRC'], {'C': 'cobblestone', 'R': 'redstone'}, 'dropper')
shaped('hopper', ['I I', 'ICI', ' I '], {'I': 'iron_ingot', 'C': 'chest'}, 'hopper')
shaped('lever', ['S', 'C'], {'S': STICK, 'C': 'cobblestone'}, 'lever')
shaped('tripwire_hook', ['I', 'S', 'P'], {'I': 'iron_ingot', 'S': STICK, 'P': P}, 'tripwire_hook', 2)
shaped('redstone_torch', ['R', 'S'], {'R': 'redstone', 'S': STICK}, 'redstone_torch')
shaped('redstone_lamp', [' R ', 'RGR', ' R '], {'R': 'redstone', 'G': 'glowstone'}, 'redstone_lamp')
shaped('daylight_detector', ['GGG', 'QQQ', 'SSS'], {'G': 'glass', 'Q': 'quartz', 'S': '#minecraft:wooden_slabs'}, 'daylight_detector')
shaped('target', [' R ', 'RHR', ' R '], {'R': 'redstone', 'H': 'hay_block'}, 'target')
shaped('stone_button', ['S'], {'S': 'stone'}, 'stone_button')
shaped('polished_blackstone_button', ['S'], {'S': 'polished_blackstone'}, 'polished_blackstone_button')
shaped('stone_pressure_plate', ['SS'], {'S': 'stone'}, 'stone_pressure_plate')
shaped('polished_blackstone_pressure_plate', ['SS'], {'S': 'polished_blackstone'}, 'polished_blackstone_pressure_plate')
shaped('light_weighted_pressure_plate', ['GG'], {'G': 'gold_ingot'}, 'light_weighted_pressure_plate')
shaped('heavy_weighted_pressure_plate', ['II'], {'I': 'iron_ingot'}, 'heavy_weighted_pressure_plate')
shaped('tnt', ['GSG', 'SGS', 'GSG'], {'G': 'gunpowder', 'S': '#minecraft:sand'}, 'tnt')
shaped('rail', ['I I', 'ISI', 'IRI'], {'I': 'iron_ingot', 'S': STICK, 'R': 'redstone'}, 'rail', 16)
shaped('golden_rail', ['G G', 'GSG', 'GRG'], {'G': 'gold_ingot', 'S': STICK, 'R': 'redstone'}, 'golden_rail', 6)
shaped('detector_rail', ['I I', 'IPI', 'IRI'], {'I': 'iron_ingot', 'P': 'stone_pressure_plate', 'R': 'redstone'}, 'detector_rail', 6)
shaped('activator_rail', ['ISI', 'IRI', 'ISI'], {'I': 'iron_ingot', 'S': STICK, 'R': 'redstone_torch'}, 'activator_rail', 6)
shaped('iron_door', ['II', 'II', 'II'], {'I': 'iron_ingot'}, 'iron_door', 3)
shaped('iron_trapdoor', ['II', 'II'], {'I': 'iron_ingot'}, 'iron_trapdoor')
shaped('minecart', ['I I', 'III'], {'I': 'iron_ingot'}, 'minecart')
for cart, blk in [('chest_minecart', 'chest'), ('hopper_minecart', 'hopper'), ('tnt_minecart', 'tnt'), ('command_block_minecart', None)]:
    if blk: shapeless(cart, [blk, 'minecart'], cart)
shaped('crafter', ['III', 'ICI', 'RDR'], {'I': 'iron_ingot', 'C': 'crafting_table', 'R': 'redstone', 'D': 'dropper'}, 'crafter')
shaped('torch', ['C', 'S'], {'C': '#minecraft:coals', 'S': STICK}, 'torch', 4)
shaped('soul_torch', ['C', 'S', 'B'], {'C': '#minecraft:coals', 'S': STICK, 'B': '#minecraft:soul_fire_base_blocks'}, 'soul_torch', 4)
shaped('lantern', ['NNN', 'NTN', 'NNN'], {'N': 'iron_nugget', 'T': 'torch'}, 'lantern')
shaped('soul_lantern', ['NNN', 'NTN', 'NNN'], {'N': 'iron_nugget', 'T': 'soul_torch'}, 'soul_lantern')
shaped('iron_chain', ['N', 'I', 'N'], {'N': 'iron_nugget', 'I': 'iron_ingot'}, 'iron_chain')
shaped('end_rod', ['R', 'P'], {'R': 'blaze_rod', 'P': 'popped_chorus_fruit'}, 'end_rod', 4)
shapeless('fire_charge', ['gunpowder', 'blaze_powder', '#minecraft:coals'], 'fire_charge', 3)

# ============================================================ food & misc
shapeless('blaze_powder', ['blaze_rod'], 'blaze_powder', 2)
shapeless('fermented_spider_eye', ['spider_eye', 'brown_mushroom', 'sugar'], 'fermented_spider_eye')
shapeless('magma_cream', ['blaze_powder', 'slime_ball'], 'magma_cream')
shapeless('ender_eye', ['ender_pearl', 'blaze_powder'], 'ender_eye')
shapeless('mushroom_stew', ['red_mushroom', 'brown_mushroom', 'bowl'], 'mushroom_stew')
shapeless('mushroom_stew_b', ['brown_mushroom', 'brown_mushroom', 'bowl'], 'mushroom_stew')
shapeless('mushroom_stew_r', ['red_mushroom', 'red_mushroom', 'bowl'], 'mushroom_stew')
shapeless('rabbit_stew_a', ['baked_potato', 'cooked_rabbit', 'bowl', 'carrot', 'red_mushroom'], 'rabbit_stew')
shapeless('rabbit_stew_b', ['baked_potato', 'cooked_rabbit', 'bowl', 'carrot', 'brown_mushroom'], 'rabbit_stew')
shaped('beetroot_soup', ['BBB', 'BBB', ' B '], {'B': 'beetroot'}, 'beetroot_soup') if False else shapeless('beetroot_soup', ['beetroot'] * 6 + ['bowl'], 'beetroot_soup')
shapeless('pumpkin_pie', ['pumpkin', 'sugar', 'egg'], 'pumpkin_pie')
shaped('cake', ['MMM', 'SES', 'WWW'], {'M': 'milk_bucket', 'S': 'sugar', 'E': 'egg', 'W': 'wheat'}, 'cake')
shaped('cookie', ['WCW'], {'W': 'wheat', 'C': 'cocoa_beans'}, 'cookie', 8)
shaped('bread', ['WWW'], {'W': 'wheat'}, 'bread')
shaped('golden_apple', ['GGG', 'GAG', 'GGG'], {'G': 'gold_ingot', 'A': 'apple'}, 'golden_apple')
shaped('golden_carrot', ['NNN', 'NCN', 'NNN'], {'N': 'gold_nugget', 'C': 'carrot'}, 'golden_carrot')
shaped('glistering_melon_slice', ['NNN', 'NMN', 'NNN'], {'N': 'gold_nugget', 'M': 'melon_slice'}, 'glistering_melon_slice')
shaped('melon_block', ['MMM', 'MMM', 'MMM'], {'M': 'melon_slice'}, 'melon_block')
shapeless('melon_seeds', ['melon_slice'], 'melon_seeds')
shapeless('pumpkin_seeds', ['pumpkin'], 'pumpkin_seeds', 4)
shapeless('sugar', ['sugar_cane'], 'sugar')
shapeless('sugar_from_honey', ['honey_bottle'], 'sugar', 3)
shaped('paper', ['CCC'], {'C': 'sugar_cane'}, 'paper', 3)
shapeless('book', ['paper', 'paper', 'paper', 'leather'], 'book')
shapeless('writable_book', ['book', 'ink_sac', 'feather'], 'writable_book')
shaped('empty_map', ['PPP', 'PCP', 'PPP'], {'P': 'paper', 'C': 'compass'}, 'empty_map')
shaped('glass_bottle', ['G G', ' G '], {'G': 'glass'}, 'glass_bottle', 3)
shaped('cauldron', ['I I', 'I I', 'III'], {'I': 'iron_ingot'}, 'cauldron')
shaped('brewing_stand', [' B ', 'CCC'], {'B': 'blaze_rod', 'C': '#minecraft:stone_crafting_materials'}, 'brewing_stand')
shaped('anvil', ['BBB', ' I ', 'III'], {'B': 'iron_block', 'I': 'iron_ingot'}, 'anvil')
shaped('enchanting_table', [' B ', 'DOD', 'OOO'], {'B': 'book', 'D': 'diamond', 'O': 'obsidian'}, 'enchanting_table')
shaped('ender_chest', ['OOO', 'OEO', 'OOO'], {'O': 'obsidian', 'E': 'ender_eye'}, 'ender_chest')
shaped('beacon', ['GGG', 'GNG', 'OOO'], {'G': 'glass', 'N': 'nether_star', 'O': 'obsidian'}, 'beacon')
shaped('conduit', ['NNN', 'NHN', 'NNN'], {'N': 'nautilus_shell', 'H': 'heart_of_the_sea'}, 'conduit')
shaped('bell', [' S ', 'GGG', 'GGG'], {'S': STICK, 'G': 'gold_ingot'}, 'bell')
shaped('lodestone', ['SSS', 'SIS', 'SSS'], {'S': 'chiseled_stone_bricks', 'I': 'netherite_ingot'}, 'lodestone')
shaped('respawn_anchor', ['OOO', 'GGG', 'OOO'], {'O': 'crying_obsidian', 'G': 'glowstone'}, 'respawn_anchor')
shaped('tinted_glass', [' A ', 'AGA', ' A '], {'A': 'amethyst_shard', 'G': 'glass'}, 'tinted_glass', 2)
shaped('chiseled_bookshelf', ['PPP', 'SSS', 'PPP'], {'P': P, 'S': '#minecraft:wooden_slabs'}, 'chiseled_bookshelf')
shaped('decorated_pot', [' B ', 'B B', ' B '], {'B': 'brick'}, 'decorated_pot')
shaped('flower_pot', ['B B', ' B '], {'B': 'brick'}, 'flower_pot')
shaped('mace', ['H', 'B'], {'H': 'heavy_core', 'B': 'breeze_rod'}, 'mace')
shapeless('firework_rocket_1', ['paper', 'gunpowder'], 'firework_rocket', 3, 0, nbt_flight(1))
shapeless('firework_rocket_2', ['paper', 'gunpowder', 'gunpowder'], 'firework_rocket', 3, 0, nbt_flight(2))
shapeless('firework_rocket_3', ['paper', 'gunpowder', 'gunpowder', 'gunpowder'], 'firework_rocket', 3, 0, nbt_flight(3))
LEATHER_COLORS = {'white': 0xF9FFFE, 'orange': 0xF9801D, 'magenta': 0xC74EBD, 'light_blue': 0x3AB3DA, 'yellow': 0xFED83D, 'lime': 0x80C71F, 'pink': 0xF38BAA,
                  'gray': 0x474F52, 'light_gray': 0x9D9D97, 'cyan': 0x169C9C, 'purple': 0x8932B8, 'blue': 0x3C44AA, 'brown': 0x835432, 'green': 0x5E7C16,
                  'red': 0xB02E26, 'black': 0x1D1D21}
for piece in ['helmet', 'chestplate', 'leggings', 'boots', 'horse_armor']:
    for c in W:
        shapeless(f'leather_{piece}_{c}', [f'leather_{piece}@*', f'{c}_dye'], f'leather_{piece}', 1, 0, flags='E', nbt=nbt_color(struct.unpack('<i', struct.pack('<I', 0xFF000000 | LEATHER_COLORS[c]))[0]))
for i, flower in enumerate(['dandelion', 'poppy', 'allium', 'azure_bluet', 'red_tulip', 'oxeye_daisy', 'cornflower', 'lily_of_the_valley', 'blue_orchid']):
    pass
# remainders and unsupported specials are documented in docs/CRAFTING.md

# ============================================================ stonecutter (one input -> one output, any number)
_sc_seen = set()
def sc(inp, out, n=1):
    if (inp, out) in _sc_seen: return
    _sc_seen.add((inp, out))
    shapeless(f'{out}_from_{inp}_stonecutting', [inp], out, n, 0, None, 'S')
for base, st, sl, wl in fam:
    if st: sc(base, st, 1)
    if sl: sc(base, sl, 2)
    if wl: sc(base, wl, 1)
for a, b, n in [('stone', 'stone_bricks', 1), ('stone', 'chiseled_stone_bricks', 1), ('stone_bricks', 'chiseled_stone_bricks', 1),
                ('stone', 'stone_brick_stairs', 1), ('stone', 'stone_brick_slab', 2), ('stone', 'stone_brick_wall', 1),
                ('cobblestone', 'stone', 0), ('andesite', 'polished_andesite', 1), ('diorite', 'polished_diorite', 1), ('granite', 'polished_granite', 1),
                ('andesite', 'polished_andesite_stairs', 1), ('andesite', 'polished_andesite_slab', 2), ('diorite', 'polished_diorite_stairs', 1),
                ('diorite', 'polished_diorite_slab', 2), ('granite', 'polished_granite_stairs', 1), ('granite', 'polished_granite_slab', 2),
                ('sandstone', 'cut_sandstone', 1), ('sandstone', 'chiseled_sandstone', 1), ('sandstone', 'cut_sandstone_slab', 2), ('sandstone', 'smooth_sandstone', 0),
                ('red_sandstone', 'cut_red_sandstone', 1), ('red_sandstone', 'chiseled_red_sandstone', 1), ('red_sandstone', 'cut_red_sandstone_slab', 2),
                ('quartz_block', 'chiseled_quartz_block', 1), ('quartz_block', 'quartz_pillar', 1), ('quartz_block', 'quartz_bricks', 1),
                ('purpur_block', 'purpur_pillar', 1), ('end_stone', 'end_bricks', 1), ('end_stone', 'end_brick_stairs', 1), ('end_stone', 'end_stone_brick_slab', 2),
                ('end_stone', 'end_stone_brick_wall', 1), ('prismarine', 'prismarine_bricks', 1), ('prismarine', 'prismarine_brick_slab', 2),
                ('prismarine', 'prismarine_bricks_stairs', 1), ('prismarine', 'dark_prismarine', 0),
                ('blackstone', 'polished_blackstone', 1), ('blackstone', 'chiseled_polished_blackstone', 1), ('blackstone', 'polished_blackstone_bricks', 1),
                ('blackstone', 'polished_blackstone_stairs', 1), ('blackstone', 'polished_blackstone_slab', 2), ('blackstone', 'polished_blackstone_wall', 1),
                ('blackstone', 'polished_blackstone_brick_stairs', 1), ('blackstone', 'polished_blackstone_brick_slab', 2), ('blackstone', 'polished_blackstone_brick_wall', 1),
                ('polished_blackstone', 'chiseled_polished_blackstone', 1), ('polished_blackstone', 'polished_blackstone_bricks', 1),
                ('polished_blackstone', 'polished_blackstone_brick_stairs', 1), ('polished_blackstone', 'polished_blackstone_brick_slab', 2),
                ('polished_blackstone', 'polished_blackstone_brick_wall', 1),
                ('cobbled_deepslate', 'polished_deepslate', 1), ('cobbled_deepslate', 'deepslate_bricks', 1), ('cobbled_deepslate', 'deepslate_tiles', 1),
                ('cobbled_deepslate', 'chiseled_deepslate', 1), ('cobbled_deepslate', 'polished_deepslate_stairs', 1), ('cobbled_deepslate', 'polished_deepslate_slab', 2),
                ('cobbled_deepslate', 'polished_deepslate_wall', 1), ('cobbled_deepslate', 'deepslate_brick_stairs', 1), ('cobbled_deepslate', 'deepslate_brick_slab', 2),
                ('cobbled_deepslate', 'deepslate_brick_wall', 1), ('cobbled_deepslate', 'deepslate_tile_stairs', 1), ('cobbled_deepslate', 'deepslate_tile_slab', 2),
                ('cobbled_deepslate', 'deepslate_tile_wall', 1),
                ('polished_deepslate', 'deepslate_bricks', 1), ('polished_deepslate', 'deepslate_tiles', 1), ('polished_deepslate', 'chiseled_deepslate', 1),
                ('deepslate_bricks', 'deepslate_tiles', 1), ('deepslate_bricks', 'chiseled_deepslate', 1),
                ('tuff', 'polished_tuff', 1), ('tuff', 'tuff_bricks', 1), ('tuff', 'chiseled_tuff', 1), ('tuff', 'chiseled_tuff_bricks', 1),
                ('tuff', 'polished_tuff_stairs', 1), ('tuff', 'polished_tuff_slab', 2), ('tuff', 'polished_tuff_wall', 1),
                ('tuff', 'tuff_brick_stairs', 1), ('tuff', 'tuff_brick_slab', 2), ('tuff', 'tuff_brick_wall', 1),
                ('polished_tuff', 'tuff_bricks', 1), ('polished_tuff', 'chiseled_tuff', 1), ('tuff_bricks', 'chiseled_tuff_bricks', 1),
                ('resin_bricks', 'chiseled_resin_bricks', 1), ('mud_bricks', 'mud_brick_stairs', 1),
                ('stone', 'stone_button', 0)]:
    if n: sc(a, b, n)
for pre in ['', 'exposed_', 'weathered_', 'oxidized_', 'waxed_', 'waxed_exposed_', 'waxed_weathered_', 'waxed_oxidized_']:
    blk = 'copper_block' if pre == '' else pre + 'copper'
    cut = pre + 'cut_copper'
    sc(blk, cut, 4); sc(blk, cut + '_stairs', 4); sc(blk, cut + '_slab', 8)
    sc(cut, cut + '_stairs', 1); sc(cut, cut + '_slab', 2)
    sc(blk, pre + 'chiseled_copper', 4); sc(cut, pre + 'chiseled_copper', 1); sc(blk, pre + 'copper_grate', 4)

# ============================================================ smithing table: netherite upgrade (template + diamond gear + ingot)
for piece in ['helmet', 'chestplate', 'leggings', 'boots', 'sword', 'axe', 'pickaxe', 'shovel', 'hoe']:
    add(f'netherite_{piece}_smithing', 'm', 0, 0, ['netherite_upgrade_smithing_template', f'diamond_{piece}@*', 'netherite_ingot'], f'netherite_{piece}', 1, 0, b'', 'M')

# ============================================================ tags (server side membership)
planks = [f'{w}_planks' for w in OVERWORLD + NETHER] + ['bamboo_planks']
logs_burn = [x for w in OVERWORLD for x in (f'{w}_log', f'stripped_{w}_log', f'{w}_wood', f'stripped_{w}_wood')]
logs_all = logs_burn + [x for w in NETHER for x in (f'{w}_stem', f'stripped_{w}_stem', f'{w}_hyphae', f'stripped_{w}_hyphae')]
TAGS = {
    'minecraft:planks': planks,
    'minecraft:logs': logs_all,
    'minecraft:logs_that_burn': logs_burn,
    'minecraft:coals': ['coal', 'charcoal'],
    'minecraft:wooden_slabs': [f'{w}_slab' for w in OVERWORLD + NETHER + ['bamboo']] + ['bamboo_mosaic_slab'],
    'minecraft:stone_tool_materials': ['cobblestone', 'blackstone', 'cobbled_deepslate'],
    'minecraft:stone_crafting_materials': ['cobblestone', 'blackstone', 'cobbled_deepslate'],
    'minecraft:soul_fire_base_blocks': ['soul_sand', 'soul_soil'],
    'minecraft:wool': [f'{c}_wool' for c in W],
    'minecraft:sand': ['sand', 'red_sand'],
    'minecraft:moss_sources': ['vine', 'moss_block'],
    'minecraft:shulker_boxes': ['undyed_shulker_box'] + [f'{c}_shulker_box' for c in W],
    'minecraft:bundles': ['bundle'] + [f'{c}_bundle' for c in W],
    'minecraft:harnesses': [f'{c}_harness' for c in W],
}
for t in list(TAGS): TAGS[t] = [i for i in TAGS[t] if i in reg]

# ============================================================ coverage report + output
outs = {r[5] for r in R}
report = []
if '--report' in sys.argv:
    craftable_hint = [n for n in sorted(cre) if n not in outs and any(n.endswith(s) for s in ('_stairs', '_slab', '_wall', '_planks', '_door', '_boat', '_helmet', '_boots', '_pickaxe', '_sword', '_chest', '_shelf'))]
    print('creative items with a typical crafted-item name but no recipe here:', craftable_hint)
for rid, bad in dropped: print('DROPPED', rid, bad, file=sys.stderr)

def cstr(s): return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'
lines = ['// GENERATED by tools/gen_recipes.py -- do not edit by hand.', '// Every recipe the server knows (see docs/CRAFTING.md for what is and is not covered).',
         '#include "Crafting.h"', '', 'namespace crafting {', '', 'const RecipeRow kRecipeRows[] = {']
seen = set()
for rid, kind, w, h, ings, out, n, aux, nbt, flags in R:
    base = rid; k = 2
    while rid in seen: rid = f'{base}_{k}'; k += 1
    seen.add(rid)
    lines.append(f'    {{{cstr("minecraft:" + rid)}, \'{kind}\', {w}, {h}, {cstr(";".join(i if i.startswith("#") or i == " " else "minecraft:" + i for i in ings))}, '
                 f'{cstr("minecraft:" + out)}, {n}, {aux}, {cstr(binascii.hexlify(nbt).decode())}, {cstr(flags)}}},')
lines += ['};', 'const size_t kRecipeRowCount = sizeof(kRecipeRows) / sizeof(kRecipeRows[0]);', '', 'const TagRow kTagRows[] = {']
for t, items in sorted(TAGS.items()):
    lines.append(f'    {{{cstr(t)}, {cstr(";".join("minecraft:" + i for i in items))}}},')
lines += ['};', 'const size_t kTagRowCount = sizeof(kTagRows) / sizeof(kTagRows[0]);', '', '}  // namespace crafting', '']
open(f'{ROOT}/LBBNet/Server/RecipeData.cpp', 'w').write('\n'.join(lines))
print(f'{len(R)} recipes, {len(dropped)} dropped, {len(TAGS)} tags')
