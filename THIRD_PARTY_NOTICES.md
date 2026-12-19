# Third-party components

The full license texts are copied into the `licenses/` folder of each release archive at packaging time. If this list and those files disagree, the files win.

| Component | License | How it is used |
| --- | --- | --- |
| OpenSSL 3 | Apache 2.0 | Linux: system library. Windows: linked into the exe |
| zlib | zlib | Linux: system library. Windows: linked into the exe |
| libdatachannel | MPL 2.0 | Linked into the binary |
| libjuice | MPL 2.0 | Part of libdatachannel |
| usrsctp | BSD 3-Clause | Part of libdatachannel |
| plog | MIT | Part of libdatachannel |
| leveldb-mcpe (Google leveldb, Mojang's fork) | BSD 3-Clause | Linked into the binary |
| Microsoft Visual C++ runtime | Microsoft redistribution terms | Windows only, linked into the exe |
| CloudburstMC/Data (block palette) | Apache 2.0 | Block names and states compiled into `BlockSchemaData.cpp` |
| pmmp/BedrockBlockUpgradeSchema | CC0 1.0 | Old-version upgrade rules compiled into `BlockSchemaData.cpp` |
