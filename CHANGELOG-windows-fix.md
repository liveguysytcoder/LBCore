# Changelog: Windows link fix

- CMakeLists.txt: the downloaded leveldb-mcpe is now built as a STATIC library (the fork forces SHARED).
  Fixes 19 LNK2019/LNK2001 leveldb_* errors on Windows. Linux no longer needs a separate libleveldb_mcpe.so.
- No C++ or game logic changed.
