#include "Gitlite.h"

#include <iostream>
#include <queue>
#include <stdexcept>
#include <unordered_set>

// =============================================================================
// 合并。整件事拆成三问：
//   1. 两个分支从哪个提交开始分叉？（splitPoint）
//   2. 对每个文件，分割点、当前分支、被合并分支各是什么版本？（三方比较）
//   3. 把结果写回工作区，再创建一个有两个父提交的新提交。
// 第 2 问是重点：README 列了 8 条规则，其实只是三个版本两两比较的四种组合。
// =============================================================================

namespace gitlite {
namespace {

// A missing path has no blob ID. A tracked empty file still has a SHA-1 ID.
// 从快照里取某个文件的 blob ID；文件不存在就返回空串。
// 空串只能表示"没有这个文件"——空文件的 blob ID 是一串真实的 SHA-1，不是空串。
const std::string& blobAt(const Snapshot& files, const std::string& path) {
    static const std::string missing;
    const auto file = files.find(path);
    return file == files.end() ? missing : file->second;
}

void appendVersion(std::string& conflict, const std::string& content) {
    conflict += content;
    if (!content.empty() && content.back() != '\n') {
        conflict += '\n';
    }
}

// 冲突文件的格式（三个标记行各占一行）：
//   <<<<<<< HEAD
//   （当前分支的内容）
//   =======
//   （被合并分支的内容）
//   >>>>>>>
// 某一侧文件被删了就当空内容；内容末尾没有换行就先补一个，
// 否则两个版本会粘在同一行上。
std::string conflictContents(const std::string& current, const std::string& given) {
    std::string conflict = "<<<<<<< HEAD\n";
    appendVersion(conflict, current);
    conflict += "=======\n";
    appendVersion(conflict, given);
    conflict += ">>>>>>>\n";
    return conflict;
}

} // namespace

// 找分割点（共同祖先）：
//   1. 先把当前分支头的所有祖先（含自己）收进一个集合；
//   2. 从被合并分支头开始**广度优先**往回走，第一次踩到集合里的提交就是分割点。
// 用 BFS 是为了拿到"离被合并分支最近"的那个共同祖先；
// 同一层有多个候选时，按父提交被记录的顺序入队，结果才是确定的。
std::string Repo::splitPoint(const std::string& currentHead,
                             const std::string& givenHead) const {
    std::unordered_set<std::string> currentAncestors;
    std::vector<std::string> pending{currentHead};
    while (!pending.empty()) {
        const std::string id = pending.back();
        pending.pop_back();
        if (currentAncestors.insert(id).second) {
            const Commit commit = loadCommit(id);
            pending.insert(pending.end(), commit.parents.begin(), commit.parents.end());
        }
    }

    // Keep the parents' recorded order when two common ancestors tie in distance.
    std::queue<std::string> queue;
    std::unordered_set<std::string> visited{givenHead};
    queue.push(givenHead);
    while (!queue.empty()) {
        const std::string id = queue.front();
        queue.pop();
        if (currentAncestors.count(id) != 0) {
            return id;
        }
        for (const auto& parent : loadCommit(id).parents) {
            if (visited.insert(parent).second) {
                queue.push(parent);
            }
        }
    }
    throw std::logic_error("Gitlite histories must share the initial commit.");
}

// 检查顺序严格按 README：
//   暂存区有没有未提交改动 → 分支是否存在 → 是否在合并自己 → 未跟踪文件。
// 前三个检查都在任何写入之前，所以失败时仓库一个字节都没变。
void Repo::merge(const std::string& branch) {
    if (!state.added.empty() || !state.removed.empty()) {
        fail("You have uncommitted changes.");
    }
    const std::string givenHead = branchId(branch);
    if (givenHead.empty()) {
        fail("A branch with that name does not exist.");
    }
    if (branch == state.current) {
        fail("Cannot merge a branch with itself.");
    }

    const std::string currentHead = headId();
    const std::string baseId = splitPoint(currentHead, givenHead);
    if (baseId == givenHead) {
        std::cout << "Given branch is an ancestor of the current branch.\n";
        return;
    }

    const Commit current = loadCommit(currentHead);
    const Commit given = loadCommit(givenHead);
    if (baseId == currentHead) {
        checkUntracked(given.files);
        replaceWorktree(current.files, given.files);
        advanceHead(givenHead);
        state.clearStage();
        saveState();
        std::cout << "Current branch fast-forwarded.\n";
        return;
    }

    const Commit base = loadCommit(baseId);
    std::set<std::string> paths;
    for (const auto* snapshot : {&base.files, &current.files, &given.files}) {
        for (const auto& entry : *snapshot) {
            paths.insert(entry.first);
        }
    }

    Commit merged{current.files, {currentHead, givenHead}, now(),
                  "Merged " + branch + " into " + state.current + "."};
    std::set<std::string> changes;
    std::set<std::string> conflicts;
    // 三方比较。把三个版本记成 base / ours / theirs：
    //   ours == theirs   → 两边改得一样（或都没改），不用动；
    //   theirs == base   → 只有当前分支改了，保留当前版本；
    //   ours == base     → 只有对方改了：对方删了就删，否则换成对方版本；
    //   以上都不满足     → 两边都改了且不一样，冲突。
    // README 的 8 条规则，就是这四种情况按"文件在不在"展开后的结果。
    for (const auto& path : paths) {
        const auto& original = blobAt(base.files, path);
        const auto& ours = blobAt(current.files, path);
        const auto& theirs = blobAt(given.files, path);

        if (ours == theirs || theirs == original) {
            continue;
        }
        changes.insert(path);
        if (ours != original) {
            conflicts.insert(path);
        } else if (theirs.empty()) {
            merged.files.erase(path);
        } else {
            merged.files[path] = theirs;
        }
    }

    // The prescribed failure must leave objects, references, and work files untouched.
    checkUntracked(changes);
    for (const auto& path : conflicts) {
        const auto& ours = blobAt(current.files, path);
        const auto& theirs = blobAt(given.files, path);
        const std::string oursContent = ours.empty() ? std::string{} : loadBlob(ours);
        const std::string theirsContent = theirs.empty() ? std::string{} : loadBlob(theirs);
        merged.files[path] = saveBlob(conflictContents(oursContent, theirsContent));
    }
    for (const auto& path : changes) {
        const auto& id = blobAt(merged.files, path);
        if (id.empty()) {
            removeWorkFile(path);
        } else {
            writeWorkFile(path, loadBlob(id));
        }
    }

    // A normal merge records two parents even when the snapshot stays identical.
    advanceHead(saveCommit(merged));
    state.clearStage();
    saveState();
    if (!conflicts.empty()) {
        std::cout << "Encountered a merge conflict.\n";
    }
}

} // namespace gitlite
