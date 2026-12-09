# Bonus 精简版 · diff 和 show 怎样得到一份补丁

本版包含 Subtask 1–5、Complement 和算法 Bonus。仓库通过本地分支和标签定位提交，通过每次提交的文件清单定位 blob。命令门面选择比较的两侧，差异算法集中在 [src/Diff.cpp](src/Diff.cpp)。

| 命令 | 比较什么 |
| --- | --- |
| `diff`、`diff rev` | 当前头或指定提交与工作区。只查旧提交已跟踪的文件。 |
| `diff old new` | 两个提交的文件名并集。缺失文件和存在的空文件有不同的文件头。 |
| `show`、`show rev` | 先打印日志，再与第一父提交比较。初始提交只打印日志。 |

先看 `splitLines` 如何保留换行，再看 `makeEdits` 为什么在可保留同样多行时先删除旧行。最后用 `collectHunks` 和 `printHunks` 核对区段边界、上下文和行号。[本版设计说明](DESIGN.md)

在 WSL / Linux 中构建并核对评分。

```bash
cmake -S . -B build
cmake --build build
cd testing
python3 tester.py samples/Bonus-diff-*.in samples/Bonus-show-*.in
make check
```

第一轮 7 个用例合计 15 分。第二轮加入 Basic 和 Complement，合计 72 个用例、80 个机器评测分。
