#include "Gitlite.h"

#include <algorithm>
#include <iostream>
#include <optional>
#include <string_view>

// =============================================================================
// diff：按行比较两个版本的同一个文件，输出成 git 风格的 hunk。
//   1. 把文件切成"行"，每行带着自己的换行符（这样 CRLF 和 LF 才分得清）；
//   2. 用最长公共子序列（LCS）找出"哪些行没变"，剩下的就是增删；
//   3. 把相邻的改动合并成 hunk，前后各带 3 行上下文。
// show 只是"先打印提交信息，再拿它和第一个父提交做一次 diff"。
// =============================================================================

namespace gitlite {
namespace {

using Lines = std::vector<std::string_view>;

// 按 '\n' 切，并且把 '\n' 留在这一行末尾：
//   "a\nb\n" → ["a\n", "b\n"]   （2 行）
//   "a\nb"   → ["a\n", "b"]     （最后一行没有换行符）
//   ""       → []               （空文件 0 行）
// 保留换行符是后面判断 "No newline at end of file" 的唯一依据。
Lines splitLines(std::string_view bytes) {
    Lines result;
    std::size_t start = 0;
    while (start < bytes.size()) {
        const auto newline = bytes.find('\n', start);
        const auto end = newline == std::string_view::npos ? bytes.size() : newline + 1;
        result.push_back(bytes.substr(start, end - start));
        start = end;
    }
    return result;
}

struct Edit {
    char kind;
    std::string_view line;
};

// lengths[i][j] = 旧文件从第 i 行起、新文件从第 j 行起的 LCS 长度。
// 从后往前填表，然后从前往后走：
//   两边这一行相同 → 记一个空格（上下文）；
//   否则看往下走和往右走哪边 LCS 更长 → 决定删旧行还是加新行。
// 平局时规定先删旧行（>= 那一边），否则同一组输入可能有两种输出。
std::vector<Edit> makeEdits(const Lines& oldLines, const Lines& newLines) {
    const auto oldSize = oldLines.size();
    const auto newSize = newLines.size();
    // lengths[i][j] is the LCS length of the suffixes beginning at i and j.
    std::vector<std::vector<std::size_t>> lengths(
        oldSize + 1, std::vector<std::size_t>(newSize + 1));
    for (auto i = oldSize; i > 0; --i) {
        for (auto j = newSize; j > 0; --j) {
            if (oldLines[i - 1] == newLines[j - 1]) {
                lengths[i - 1][j - 1] = 1 + lengths[i][j];
            } else {
                lengths[i - 1][j - 1] = std::max(lengths[i][j - 1], lengths[i - 1][j]);
            }
        }
    }

    std::vector<Edit> edits;
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < oldSize || j < newSize) {
        if (i < oldSize && j < newSize && oldLines[i] == newLines[j]) {
            edits.push_back({' ', oldLines[i]});
            ++i;
            ++j;
        } else if (i < oldSize && (j == newSize || lengths[i + 1][j] >= lengths[i][j + 1])) {
            // On a tie, deletion precedes insertion.
            edits.push_back({'-', oldLines[i++]});
        } else {
            edits.push_back({'+', newLines[j++]});
        }
    }
    return edits;
}

struct Hunk {
    std::size_t start;
    std::size_t end;
};

// 每处改动前后各取 3 行上下文，形成 [start, end)。
// 如果两段上下文"挨上"了（中间只剩不超过 6 行公共行），就合成一个 hunk，
// 不然输出会碎成很多小段，人眼来回跳。
std::vector<Hunk> collectHunks(const std::vector<Edit>& edits) {
    std::vector<Hunk> hunks;
    constexpr std::size_t context = 3;
    for (std::size_t i = 0; i < edits.size(); ++i) {
        if (edits[i].kind == ' ') {
            continue;
        }
        const auto start = i > context ? i - context : 0;
        const auto end = std::min(edits.size(), i + context + 1);
        // Touching intervals represent exactly six common lines between changes.
        if (hunks.empty() || start > hunks.back().end) {
            hunks.push_back({start, end});
        } else {
            hunks.back().end = end;
        }
    }
    return hunks;
}

struct LineCount {
    std::size_t oldLines = 0;
    std::size_t newLines = 0;
};

// 行号不是数出来的，是用前缀和算出来的：
// before[i] 记录前 i 条编辑里旧/新文件各占多少行。
// 所以 hunk 的起始行 = 进入这个 hunk 之前已经走过的行数 + 1；
// 如果这一侧一行都没有（纯新增 / 纯删除且没有上下文），起始行写 0。
void printHunks(const std::vector<Edit>& edits) {
    std::vector<LineCount> before(edits.size() + 1);
    for (std::size_t i = 0; i < edits.size(); ++i) {
        before[i + 1].oldLines = before[i].oldLines + (edits[i].kind != '+');
        before[i + 1].newLines = before[i].newLines + (edits[i].kind != '-');
    }
    for (const auto& [start, end] : collectHunks(edits)) {
        const auto oldCount = before[end].oldLines - before[start].oldLines;
        const auto newCount = before[end].newLines - before[start].newLines;
        const auto oldStart = oldCount == 0 ? 0 : before[start].oldLines + 1;
        const auto newStart = newCount == 0 ? 0 : before[start].newLines + 1;
        std::cout << "@@ -" << oldStart << ',' << oldCount
                  << " +" << newStart << ',' << newCount << " @@\n";
        for (auto i = start; i < end; ++i) {
            const auto& edit = edits[i];
            std::cout << edit.kind << edit.line;
            if (edit.line.back() != '\n') {
                std::cout << "\n\\ No newline at end of file\n";
            }
        }
    }
}

using FileContent = std::optional<std::string>;

// 一个文件的 diff 头：
//   diff --gitlite a/f.txt b/f.txt
//   --- a/f.txt        （新增文件时写 /dev/null）
//   +++ b/f.txt        （删除文件时写 /dev/null）
// 内容完全相同就什么都不输出；空文件没有行，所以只有头、没有 hunk。
void printFileDiff(const std::string& file, const FileContent& oldContent,
                   const FileContent& newContent) {
    if (oldContent == newContent) {
        return;
    }
    std::cout << "diff --gitlite a/" << file << " b/" << file << '\n'
              << "--- " << (oldContent ? "a/" + file : "/dev/null") << '\n'
              << "+++ " << (newContent ? "b/" + file : "/dev/null") << '\n';
    const auto oldLines = oldContent ? splitLines(*oldContent) : Lines{};
    const auto newLines = newContent ? splitLines(*newContent) : Lines{};
    printHunks(makeEdits(oldLines, newLines));
}

} // namespace

// 三种形式在这里被统一：
//   diff              → 旧 = HEAD，新 = 工作区
//   diff rev          → 旧 = rev，新 = 工作区
//   diff rev1 rev2    → 旧 = rev1，新 = rev2
// 和工作区比较时，只遍历旧提交跟踪的文件：
// 工作区里新增的未跟踪文件不参与比较（README 明确要求）。
void Repo::diff(const std::string& oldId, const std::string& newId) const {
    const auto oldCommit = loadCommit(oldId);
    const bool compareWorktree = newId.empty();
    const auto newFiles = compareWorktree ? Snapshot{} : loadCommit(newId).files;

    std::set<std::string> paths;
    for (const auto* snapshot : {&oldCommit.files, &newFiles}) {
        for (const auto& entry : *snapshot) {
            paths.insert(entry.first);
        }
    }
    const auto readSnapshotFile = [this](const Snapshot& files, const std::string& name) -> FileContent {
        const auto found = files.find(name);
        if (found == files.end()) {
            return std::nullopt;
        }
        return loadBlob(found->second);
    };
    for (const auto& path : paths) {
        FileContent newContent;
        if (compareWorktree) {
            if (hasWorkFile(path)) {
                newContent = readWorkFile(path);
            }
        } else {
            newContent = readSnapshotFile(newFiles, path);
        }
        printFileDiff(path, readSnapshotFile(oldCommit.files, path), newContent);
    }
}

// show = 一条提交的日志 + 它和第一个父提交的 diff。
// 初始提交没有父提交，所以只打印日志，不打印 diff。
void Repo::show(const std::string& id) const {
    const auto commit = loadCommit(id);
    printCommit(id, commit);
    if (!commit.parents.empty()) {
        diff(commit.parents.front(), id);
    }
}

} // namespace gitlite
