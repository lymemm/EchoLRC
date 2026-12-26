# SQLite 3.55.0 amalgamation（vendored）

本目录的 `sqlite3.c`、`sqlite3.h`、`sqlite3ext.h` 来自 SQLite 官方 2026-12-07 发布的
`sqlite-amalgamation-3550000.zip`：

- 来源：https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip
- 压缩包 SHA-256：`c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782`
- SQLite 版本：3.55.0（`#define SQLITE_VERSION "3.55.0"`）
- 许可证：Public Domain（SQLite 官方声明；见 https://www.sqlite.org/copyright.html）

EchoLRC v0.6.6 Phase 2 将 amalgamation 直接加入 `ASRCORE_SOURCES` 编译，Windows / Linux / Android
使用同一份 SQLite 源码与版本。构建选项（CMake `target_compile_definitions`）：
`SQLITE_THREADSAFE=1`、`SQLITE_DEFAULT_FOREIGN_KEYS=1`、`SQLITE_OMIT_LOAD_EXTENSION=1`、
`SQLITE_OMIT_DEPRECATED=1`、`SQLITE_DQS=0`、`SQLITE_USE_URI=0`。

未修改 SQLite 源码。不要通过升级 SQLite 来无声改变 schema/行为：升级需同步更新本说明、归档 SHA、
`THIRD_PARTY_NOTICES.md` 与三平台 CI 测试。
