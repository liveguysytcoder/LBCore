#pragma once
#include <string>
#include <cstdint>
#include <cstddef>

using namespace std;

// One entry of the real, full vanilla item table this project already
// sends in ItemRegistry (see ItemRegistryData.cpp) -- name and the exact
// numeric NetworkID the client was told for it. ItemLookupData.cpp holds
// the actual 1934-entry table, extracted directly from
// ItemRegistryData.cpp's own kItemRegistryBody bytes (same source of
// truth, not a second guess at the id numbers) so a placed/held item's
// numeric id always matches what ItemRegistry already told the client.
struct RegisteredItem { const char* name; int32_t id; };
extern const RegisteredItem kRegisteredItems[];
extern const size_t kRegisteredItemCount;

// Reverse lookup: the numeric NetworkID a client sends back for a held
// item (in InventoryTransaction's HeldItem / ItemStackRequest slot info)
// -> its name, e.g. for figuring out what block a held item places.
// Returns "" if id doesn't match any entry (id 0 -- an empty slot -- always
// misses, which is intentional: there's nothing to place with an empty hand).
string itemNameForNetworkId(int32_t id);

// Forward lookup: name -> the SAME NetworkID already sent in ItemRegistry.
// Returns 0 (empty-stack sentinel) if the name isn't a registered item.
int32_t itemIdForName(const string& name);

// True if `name` is a full, orientation-less, state-less cube block this
// project's simplified placing logic (InventoryTransactionPacket.cpp) can
// place correctly with computeBlockHash(name, {}) -- an empty block-state
// list. Deliberately conservative: any block that needs a real state to
// look right when placed (a facing direction, an axis, a colour/variant --
// torches, stairs, logs, wool, furnaces, doors, and so on) is left OUT
// rather than guessed at, since a wrong guessed state is worse than the
// item simply not being placeable yet. Expand this list once each block
// added has actually been checked against BlockHash.h's real state
// requirements for it.
bool isSimplePlaceableBlock(const string& name);
