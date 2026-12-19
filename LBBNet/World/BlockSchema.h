#pragma once
#include <cstddef>

// Generated tables (tools/gen_block_schema.py).
// "name|key=<default>,<other values>;..." : every block and state value the client knows.
extern const char* const kBlockSchemaRows[];
extern const size_t kBlockSchemaRowCount;
// Tab-separated rules that upgrade blocks saved by older game versions.
extern const char* const kUpgradeRuleRows[];
extern const size_t kUpgradeRuleRowCount;
// "1.12 name, data value, 1.12 name, states" and "numeric id, 1.12 name".
extern const char* const kLegacyStateRows[];
extern const size_t kLegacyStateRowCount;
extern const char* const kLegacyIdRows[];
extern const size_t kLegacyIdRowCount;
extern const int kLegacyStateVersion;
