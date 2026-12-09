#include "Gitlite.h"
#include "Utils.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <utility>

// =============================================================================
// 命令层：每个函数就是 README 里的一条命令。
// 写法统一成三步：
//   1. 按 README 规定的顺序做检查（失败就直接 fail，不改任何东西）；
//   2. 在内存里改 state / 新建 commit / 改工作区文件；
//   3. saveState() 落盘。
// 检查顺序不是随便定的：README 明确"多个错误同时满足时先报哪一个"，
// 顺序错了就会出现"该报 A 却报了 B"的测试失败。
// =============================================================================

namespace gitlite {

// 查询本地分支名对应的提交 ID。
// 返回空字符串表示"这个名字不存在"，调用者据此报不同的错。
std::string Repo::branchId(const std::string& name) const {
    const auto branch = state.branches.find(name);
    return branch == state.branches.end() ? "" : branch->second;
}

std::string Repo::headId() const {
    return state.branches.at(state.current);
}

// 提交、reset 和快进合并都通过这个函数更新当前分支。
void Repo::advanceHead(const std::string& id) {
    state.branches.at(state.current) = id;
}

// add 的三种结局：
//   1. 文件根本不存在 → 报错；
//   2. 文件未跟踪、未暂存、且被 ignore → 静默成功，但什么都不记（README 规定）；
//   3. 其他情况 → 把内容存成 blob，然后：
//        * 内容和当前提交里的一模一样 → 清掉暂存（包括之前的待删除标记）；
//        * 否则 → 记为待添加，并取消待删除标记。
// "和 HEAD 相同就清空暂存"优先于"取消待删除"，这两行的顺序别写反。
void Repo::add(const std::string& file) {
    if (!hasWorkFile(file)) {
        fail("File does not exist.");
    }
    const auto head = loadCommit(headId());
    const auto tracked = head.files.find(file);
    if (tracked == head.files.end() && !state.added.count(file) && ignored(file)) {
        return;
    }
    const auto content = readWorkFile(file);
    state.removed.erase(file);
    if (tracked != head.files.end() && tracked->second == Utils::sha1(content)) {
        state.added.erase(file);
    } else {
        state.added[file] = saveBlob(content);
    }
    saveState();
}

// 新提交的快照 = 父提交的快照 + 暂存区里的增删。
// 这就是"快照式"设计的核心：先复制上一版，再覆盖改动，而不是记录差异。
// 注意先 saveCommit 再 advanceHead：万一半路失败，
// 分支指针不会指向一个还不存在的提交。
void Repo::commit(const std::string& message) {
    if (message.empty()) {
        fail("Please enter a commit message.");
    }
    if (state.added.empty() && state.removed.empty()) {
        fail("No changes added to the commit.");
    }
    const auto parentId = headId();
    Commit next{loadCommit(parentId).files, {parentId}, now(), message};
    for (const auto& [file, blob] : state.added) {
        next.files[file] = blob;
    }
    for (const auto& file : state.removed) {
        next.files.erase(file);
    }
    advanceHead(saveCommit(next));
    state.clearStage();
    saveState();
}

// rm 有两种身份，看的是"当前提交有没有跟踪它"：
//   * 只是暂存待添加（HEAD 里没有）→ 只取消暂存，工作文件留着；
//   * HEAD 里跟踪 → 标记待删除，并且真的把工作文件删掉。
void Repo::rm(const std::string& file) {
    const bool tracked = loadCommit(headId()).files.count(file) != 0;
    if (!tracked && !state.added.count(file)) {
        fail("No reason to remove the file.");
    }
    state.added.erase(file);
    if (tracked) {
        removeWorkFile(file);
        state.removed.insert(file);
    }
    saveState();
}

// 一条日志的格式（README 规定得很死）：
//   ===
//   commit <40 位 ID>
//   Merge: <父1 前 7 位> <父2 前 7 位>     ← 只有合并提交才有这行
//   Date: Sun Nov 09 20:00:05 2025 +0800
//   <消息>
//   （空行）
// 时间要按"运行时的本地时区"显示，所以必须先 localtime 再格式化。
void printCommit(const std::string& id, const Commit& commit) {
    const auto time = static_cast<std::time_t>(commit.time);
    const auto local = *std::localtime(&time);
    char date[80];
#ifdef _WIN32
    // The Windows CRT does not supply a numeric %z. Comparing calendar
    // fields also works when local midnight crosses a year boundary.
    const auto utc = *std::gmtime(&time);
    int days = local.tm_yday - utc.tm_yday;
    if (local.tm_year != utc.tm_year) {
        days = local.tm_year < utc.tm_year ? -1 : 1;
    }
    auto minutes = days * 1440 + (local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min;
    const auto sign = minutes < 0 ? '-' : '+';
    if (minutes < 0) {
        minutes = -minutes;
    }
    std::strftime(date, sizeof date, "%a %b %d %H:%M:%S %Y", &local);
    char offset[8];
    std::snprintf(offset, sizeof offset, "%c%02d%02d", sign,
                  minutes / 60, minutes % 60);
#else
    std::strftime(date, sizeof date, "%a %b %d %H:%M:%S %Y %z", &local);
#endif
    std::cout << "===\ncommit " << id << '\n';
    if (commit.parents.size() == 2) {
        std::cout << "Merge: " << commit.parents[0].substr(0, 7) << ' '
                  << commit.parents[1].substr(0, 7) << '\n';
    }
    std::cout << "Date: " << date;
#ifdef _WIN32
    std::cout << ' ' << offset;
#endif
    std::cout << '\n' << commit.message << "\n\n";
}

// 只沿第一个父提交一直走到根，等价于 git log --first-parent。
// 合并提交的第二个父提交在这里被完全忽略。
void Repo::log() const {
    auto id = headId();
    while (!id.empty()) {
        const auto commit = loadCommit(id);
        printCommit(id, commit);
        id = commit.parents.empty() ? "" : commit.parents.front();
    }
}

// 从所有本地分支和标签出发，沿每个提交的全部父引用遍历，
// 去重后按时间从新到旧输出；时间相同按完整 ID 的字典序从小到大。
// 注意起点是"引用"，不是"commits 目录里的所有文件"——
// 已经没有任何引用指向的提交不应该出现。
void Repo::globalLog() const {
    std::vector<std::string> pending;
    for (const auto* refs : {&state.branches, &state.tags}) {
        for (const auto& entry : *refs) {
            pending.push_back(entry.second);
        }
    }
    std::set<std::string> seen;
    std::vector<std::pair<std::string, Commit>> reachable;
    while (!pending.empty()) {
        auto id = std::move(pending.back());
        pending.pop_back();
        if (seen.insert(id).second) {
            auto commit = loadCommit(id);
            pending.insert(pending.end(), commit.parents.begin(), commit.parents.end());
            reachable.emplace_back(std::move(id), std::move(commit));
        }
    }
    std::sort(reachable.begin(), reachable.end(), [](const auto& a, const auto& b) {
        return a.second.time == b.second.time ? a.first < b.first : a.second.time > b.second.time;
    });
    for (const auto& [id, commit] : reachable) {
        printCommit(id, commit);
    }
}

void Repo::listTags() const {
    for (const auto& [name, id] : state.tags) {
        std::cout << name << ' ' << id << '\n';
    }
}

void Repo::tag(const std::string& name) {
    if (state.tags.count(name)) {
        fail("A tag with that name already exists.");
    }
    state.tags.emplace(name, headId());
    saveState();
}

void Repo::tag(const std::string& name, const std::string& revision) {
    if (state.tags.count(name)) {
        fail("A tag with that name already exists.");
    }
    state.tags.emplace(name, resolve(revision));
    saveState();
}

// status 不读取新的数据，它只做一件事：把"下一次 commit 会得到的快照"算出来。
//   expected = HEAD 的快照 + 暂存添加 - 暂存删除
// 再拿 expected 里的每个文件去和工作区比：
//   文件没了 → (deleted)；内容不同 → (modified)。
// 未跟踪 = 工作区里有，但既不在 expected 里、也不在 removed 里。
// （removed 里的文件如果又被重新创建，README 要求算未跟踪，所以单独判断。）
void Repo::status() const {
    std::cout << "=== Branches ===\n";
    for (const auto& entry : state.branches) {
        std::cout << (entry.first == state.current ? "*" : "") << entry.first << '\n';
    }
    std::cout << "\n=== Staged Files ===\n";
    for (const auto& entry : state.added) {
        std::cout << entry.first << '\n';
    }
    std::cout << "\n=== Removed Files ===\n";
    for (const auto& file : state.removed) {
        std::cout << file << '\n';
    }

    const auto head = loadCommit(headId());
    auto expected = head.files;
    for (const auto& [file, blob] : state.added) {
        expected[file] = blob;
    }
    for (const auto& file : state.removed) {
        expected.erase(file);
    }
    std::cout << "\n=== Modifications Not Staged For Commit ===\n";
    for (const auto& [file, blob] : expected) {
        if (!hasWorkFile(file)) {
            std::cout << file << " (deleted)\n";
        } else if (Utils::sha1(readWorkFile(file)) != blob) {
            std::cout << file << " (modified)\n";
        }
    }

    std::cout << "\n=== Untracked Files ===\n";
    for (const auto& file : workFiles()) {
        if (state.removed.count(file) || (!expected.count(file) && !ignored(file))) {
            std::cout << file << '\n';
        }
    }
}

void Repo::branch(const std::string& name) {
    if (state.branches.count(name)) {
        fail("A branch with that name already exists.");
    }
    state.branches.emplace(name, headId());
    saveState();
}

void Repo::rmBranch(const std::string& name) {
    if (!state.branches.count(name)) {
        fail("A branch with that name does not exist.");
    }
    if (name == state.current) {
        fail("Cannot remove the current branch.");
    }
    state.branches.erase(name);
    saveState();
}

// 换分支 = 换工作区的整份快照 + 记住"现在在哪个分支"。
// 三步顺序很关键：
//   1. 先查未跟踪文件（失败必须在动工作区之前退出）；
//   2. 再整体替换工作区；
//   3. 最后改 current、清暂存、落盘。
void Repo::checkoutBranch(const std::string& name) {
    const auto targetId = branchId(name);
    if (targetId.empty()) {
        fail("No such branch exists.");
    }
    if (name == state.current) {
        fail("No need to checkout the current branch.");
    }
    const auto target = loadCommit(targetId).files;
    checkUntracked(target);
    replaceWorktree(loadCommit(headId()).files, target);
    state.current = name;
    state.clearStage();
    saveState();
}

void Repo::checkoutFile(const std::string& id, const std::string& file) const {
    const auto snapshot = loadCommit(id).files;
    const auto found = snapshot.find(file);
    if (found == snapshot.end()) {
        fail("File does not exist in that commit.");
    }
    writeWorkFile(file, loadBlob(found->second));
}

// reset 和 checkout 一个分支几乎是同一件事，只差最后一步：
//   checkout：改 current（换到别的分支）；
//   reset   ：改当前分支指向的提交（分支不动，指针动）。
// 所以两者都复用 checkUntracked + replaceWorktree。
void Repo::reset(const std::string& revision) {
    const auto id = resolve(revision);
    const auto target = loadCommit(id).files;
    checkUntracked(target);
    replaceWorktree(loadCommit(headId()).files, target);
    advanceHead(id);
    state.clearStage();
    saveState();
}

} // namespace gitlite
