#ifndef GITLITE_H
#define GITLITE_H

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

// =============================================================================
// Gitlite 的数据模型。先看懂这个文件，再去看任何 .cpp 都会轻松很多。
//
// 仓库里真正需要落盘的东西只有三样：
//   1. blob   —— 某个文件的原始字节，用内容的 SHA-1 当名字（内容寻址）；
//   2. commit —— 一次提交 = 一整份文件快照 + 父提交 + 时间 + 消息；
//   3. state  —— 仓库当前的分支名、本地分支表、标签表和暂存区。
//
// 所有命令都是同一个套路：读 state 和对象 → 在内存里改 → 写回磁盘。
// 因为每条命令都是一个新进程（main 返回就结束），不存在常驻内存的仓库对象。
// =============================================================================

namespace gitlite {

// 文件名 → blob ID 的映射。注意它是"完整快照"而不是"差异"：
// 一个 commit 的 files 里存着那个时刻所有被跟踪的文件，哪怕这次一个都没改。
// 用 std::map 而不是 unordered_map 是刻意的：遍历顺序固定，
// 序列化出来的字节才固定，同样的提交内容才能算出同一个 SHA-1 ID。
using Snapshot = std::map<std::string, std::string>;
// 分支表和标签表都用有序映射保存“名字 → 提交 ID”。
using RefMap = std::map<std::string, std::string>;

// 一次提交。
// parents 的顺序有意义：普通提交只有 1 个；合并提交有 2 个，
// parents[0] 永远是"你执行 merge 时所在的分支"，parents[1] 是被合并的分支。
// log 只走 parents[0]，merge 找分割点时两个都要走。
// time 是 Unix 秒；初始提交固定为 0，message 固定为 "initial commit"。
struct Commit {
    Snapshot files;
    std::vector<std::string> parents; // Current head first, merged head second.
    std::int64_t time = 0;
    std::string message;
};

// 每次命令开始时从 .gitlite/state 整体读出来的"内存版仓库"。
//   current  —— 当前分支名，例如 "master"
//   branches —— 本地分支名 → 提交 ID
//   tags     —— 标签名 → 提交 ID（标签不会跟着新提交移动）
//   added    —— 已暂存的文件名 → blob ID（存的是内容，不是文件本身）
//   removed  —— 已暂存删除的文件名集合（只存名字）
// 所以暂存区记录的是"相对当前 HEAD 的改动"，而不是完整的下一版快照。
struct State {
    std::string current;
    RefMap branches, tags;
    Snapshot added;
    std::set<std::string> removed;

    void clearStage();
};

// 统一的失败出口：打印一条消息然后退出。
// 行为上像异常，实现上是直接 exit——README 只要求打印正确的消息，
// 并且"失败时不得改动其他东西"，所以所有检查都必须发生在写盘之前。
[[noreturn]] void fail(const std::string& message);
std::int64_t now();
void printCommit(const std::string& id, const Commit& commit);

// 一个 Repo 对象 = 一条命令的上下文：构造时把 state 读进内存，
// 命令方法改内存，最后自己调用 saveState() 落盘。
// root 是工作目录，metadata 是 root/.gitlite。
// 注意：命令里失败会直接退出，所以析构函数没有"自动保存"这回事。
class Repo {
public:
    Repo();
    explicit Repo(const std::filesystem::path& rootDirectory);
    static void init();

    void add(const std::string& file);
    void commit(const std::string& message);
    void rm(const std::string& file);
    void log() const;
    void globalLog() const;
    void listTags() const;
    void tag(const std::string& name);
    void tag(const std::string& name, const std::string& revision);
    void status() const;
    void branch(const std::string& name);
    void rmBranch(const std::string& name);
    void checkoutBranch(const std::string& name);
    void checkoutFile(const std::string& id, const std::string& file) const;
    void reset(const std::string& revision);
    void merge(const std::string& branch);
    void diff(const std::string& oldId, const std::string& newId = {}) const;
    void show(const std::string& id) const;

    // ---- 引用解析：把"名字"变成"提交 ID" ----
    // headId() 取当前分支指向的提交；resolve() 处理用户输入的 revision
    // （标签优先，其次是完整 ID，最后是唯一前缀）。
    std::string headId() const;
    std::string resolve(const std::string& revision) const;

    // ---- 下面都是内部工具，命令层不该直接碰 .gitlite 里的文件 ----
private:
    std::filesystem::path root, metadata;
    State state;
    std::vector<std::string> ignoreRules;

    Repo(const std::filesystem::path& rootDirectory, State initialState);
    std::string branchId(const std::string& name) const;
    void advanceHead(const std::string& id);
    // 合并时找"分割点"（共同祖先）。算法细节在 Merge.cpp。
    std::string splitPoint(const std::string& currentHead, const std::string& givenHead) const;
    void saveState() const;
    Commit loadCommit(const std::string& id) const;
    std::string saveCommit(const Commit& commit) const;
    std::string loadBlob(const std::string& id) const;
    std::string saveBlob(const std::string& content) const;
    std::string readWorkFile(const std::string& name) const;
    void writeWorkFile(const std::string& name, const std::string& content) const;
    void removeWorkFile(const std::string& name) const;
    bool hasWorkFile(const std::string& name) const;
    std::vector<std::string> workFiles() const;
    bool ignored(const std::string& name) const;
    void checkUntracked(const Snapshot& target) const;
    void checkUntracked(const std::set<std::string>& paths) const;
    void replaceWorktree(const Snapshot& current, const Snapshot& target) const;
};

} // namespace gitlite

#endif
