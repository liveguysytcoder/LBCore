# Changelog: Windows smoke test

- scripts/smoke_test.ps1: sends an empty line before "stop" (suspected UTF-8 BOM) and prints lbcore.log.txt when the test fails.
- No C++ or game logic changed.
