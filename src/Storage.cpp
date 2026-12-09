#include "Gitlite.h"
#include "Repository.h"
#include "Utils.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <utility>

// =============================================================================
// 存储层。这一层只干三件事：
//   1. 把内存里的结构体编码成字节，再解码回来（Encoder / Decoder）；
//   2. 管理 .gitlite 里的对象库（blobs/、commits/）和状态文件（state）；
//   3. 提供工作区、ignore、revision 解析这些和磁盘打交道的工具。
// 命令层（Commands.cpp）之所以能写得很短，就是因为脏活都在这里。
// 建议阅读顺序：readBytes → Encoder/Decoder → readState → init → resolve。
// =============================================================================

namespace gitlite {
namespace fs = std::filesystem;

namespace {

// 新版 state 以这 8 个字节开头。旧版的开头是分支名的 8 字节长度。
constexpr std::string_view stateHeader = "GLSTATE2";

// 所有文件都按二进制读写。一旦让 C++ 做文本模式转换，
// Windows 上的 \r\n 就会被悄悄改掉，blob 的 SHA-1 也就全变了。
std::string readBytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot read " + path.string());
    }
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void writeBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error("Cannot write " + path.string());
    }
}

// 编码格式是这个项目私有的约定：不要求好看，只要求"同一份数据编码出的字节
// 永远一样"和"能原样读回来"。提交 ID 就是这些字节的 SHA-1，
// 所以以后改格式要想到这里会影响已有仓库的 ID。

// Use fixed-width big-endian integers and byte-counted strings so delimiters
// in paths, messages and blobs never affect how the data is read.
class Encoder {
public:
    std::string bytes;

    void number(std::uint64_t value) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            bytes.push_back(static_cast<char>((value >> shift) & 0xff));
        }
    }

    void string(const std::string& value) {
        number(value.size());
        bytes += value;
    }

    void map(const RefMap& entries) {
        number(entries.size());
        for (const auto& [key, value] : entries) {
            string(key);
            string(value);
        }
    }
};

class Decoder {
public:
    explicit Decoder(const std::string& bytes, std::size_t offset = 0)
        : bytes(bytes), offset(offset) {}

    std::uint64_t number() {
        require(8);
        std::uint64_t value = 0;
        for (int i = 0; i < 8; ++i) {
            value = (value << 8) | static_cast<unsigned char>(bytes[offset++]);
        }
        return value;
    }

    std::string string() {
        const auto length = number();
        require(length);
        auto value = bytes.substr(offset, static_cast<std::size_t>(length));
        offset += static_cast<std::size_t>(length);
        return value;
    }

    RefMap map() {
        RefMap entries;
        for (auto count = number(); count > 0; --count) {
            auto key = string();
            auto value = string();
            entries.emplace(std::move(key), std::move(value));
        }
        return entries;
    }

private:
    const std::string& bytes;
    std::size_t offset;

    void require(std::uint64_t length) const {
        if (length > bytes.size() - offset) {
            throw std::runtime_error("Truncated Gitlite metadata");
        }
    }
};

// 读 state 的顺序必须和 saveState 写的顺序一模一样。
// 以后给 State 加字段时，两处要同时改；否则旧仓库会读不出来或读串位。
State readState(const fs::path& file) {
    const auto bytes = readBytes(file);
    const bool hasHeader = bytes.compare(0, stateHeader.size(), stateHeader) == 0;
    Decoder data(bytes, hasHeader ? stateHeader.size() : 0);
    State state;
    state.current = data.string();
    state.branches = data.map();
    state.tags = data.map();
    // 旧版在标签与暂存区之间多写了两个计数。只有两者都为零时才能无损升级。
    if (!hasHeader && (data.number() != 0 || data.number() != 0)) {
        fail("This repository contains data that requires the original Gitlite version.");
    }
    state.added = data.map();
    for (auto count = data.number(); count > 0; --count) {
        state.removed.insert(data.string());
    }
    return state;
}

// .gitliteignore 的通配符匹配：只支持 *、? 和 \ 转义，不处理子目录。
// 用一个一维 DP：match[j] 表示"规则扫到当前位置时，能否匹配文件名前 j 个字节"。
// * 的转移是从左往右"或"过去；其他字符是从右往左错一位。
bool globMatches(const std::string& pattern, std::size_t start, const std::string& name) {
    // match[j] means the tokens consumed so far match the first j bytes.
    std::vector<bool> match(name.size() + 1);
    match[0] = true;
    for (auto i = start; i < pattern.size(); ++i) {
        char token = pattern[i];
        const bool escaped = token == '\\' && i + 1 < pattern.size();
        if (escaped) {
            token = pattern[++i];
        }
        if (!escaped && token == '*') {
            for (std::size_t j = 1; j <= name.size(); ++j) {
                match[j] = match[j] || match[j - 1];
            }
        } else {
            for (auto j = name.size(); j > 0; --j) {
                match[j] = match[j - 1] && (token == name[j - 1] || (!escaped && token == '?'));
            }
            match[0] = false;
        }
    }
    return match[name.size()];
}

} // namespace

// 见 Gitlite.h 里的声明：打印后直接退出。
// 这里 abort() 只是为了让编译器相信"这个函数真的不会返回"。
[[noreturn]] void fail(const std::string& message) {
    Utils::exitWithMessage(message);
    std::abort(); // The course helper always exits.
}

std::int64_t now() {
    return static_cast<std::int64_t>(std::time(nullptr));
}

void State::clearStage() {
    added.clear();
    removed.clear();
}

// 无参构造 = 在当前工作目录打开仓库。
// 构造时做两件事：读 state；读 .gitliteignore（所以规则一改，下一条命令立刻生效）。
// state 不存在会抛异常，但 main.cpp 已经保证只有初始化过的目录才会走到这里。
Repo::Repo() : Repo(fs::current_path()) {}

Repo::Repo(const fs::path& rootDirectory)
    : Repo(rootDirectory, readState(rootDirectory / Repository::getGitliteDir() / "state")) {
    if (hasWorkFile(".gitliteignore")) {
        std::ifstream input(root / ".gitliteignore", std::ios::binary);
        std::string rule;
        while (std::getline(input, rule)) {
            if (!rule.empty() && rule.back() == '\r') {
                rule.pop_back();
            }
            if (!rule.empty() && rule.front() != '#') {
                ignoreRules.push_back(rule);
            }
        }
    }
}

Repo::Repo(const fs::path& rootDirectory, State initialState)
    : root(rootDirectory), metadata(root / Repository::getGitliteDir()), state(std::move(initialState)) {}

// init 写下的东西：
//   .gitlite/commits/<ID> —— 一个固定的初始提交（空快照、没有父、时间 0）
//   .gitlite/blobs/       —— 空目录，等着以后的 add
//   .gitlite/state        —— current = master，branches = {master: 上面那个 ID}
// 初始提交的内容完全固定很重要：所有仓库共享同一个根提交，
// 以后找共同祖先时永远找得到，也不用特判"仓库里还没有提交"的情况。
void Repo::init() {
    Repo repo(fs::current_path(), State{});
    if (fs::exists(repo.metadata)) {
        fail("A Gitlite version-control system already exists in the current directory.");
    }
    fs::create_directories(repo.metadata / "commits");
    fs::create_directory(repo.metadata / "blobs");
    Commit initial;
    initial.message = "initial commit";
    repo.state.current = "master";
    repo.state.branches.emplace("master", repo.saveCommit(initial));
    repo.saveState();
}

// 先写 state.tmp 再改名。这样即使写到一半崩溃，
// 原来的 state 还是完整的，不会留下读不出来的半个文件。
void Repo::saveState() const {
    Encoder data;
    data.bytes = stateHeader;
    data.string(state.current);
    data.map(state.branches);
    data.map(state.tags);
    data.map(state.added);
    data.number(state.removed.size());
    for (const auto& file : state.removed) {
        data.string(file);
    }
    const auto temporary = metadata / "state.tmp";
    writeBytes(temporary, data.bytes);
    fs::rename(temporary, metadata / "state");
}

Commit Repo::loadCommit(const std::string& id) const {
    const auto bytes = readBytes(metadata / "commits" / id);
    Decoder data(bytes);
    Commit commit;
    commit.time = static_cast<std::int64_t>(data.number());
    commit.message = data.string();
    for (auto count = data.number(); count > 0; --count) {
        commit.parents.push_back(data.string());
    }
    commit.files = data.map();
    return commit;
}

// 内容寻址：ID 就是序列化字节的 SHA-1。
// 先算 ID 再决定要不要写文件，同样的内容第二次提交时不会重复写。
// 这也是为什么 State 和快照都用有序 map——顺序一变，字节就变，ID 也就变了。
std::string Repo::saveCommit(const Commit& commit) const {
    Encoder data;
    data.number(static_cast<std::uint64_t>(commit.time));
    data.string(commit.message);
    data.number(commit.parents.size());
    for (const auto& parent : commit.parents) {
        data.string(parent);
    }
    data.map(commit.files);
    const auto id = Utils::sha1(data.bytes);
    const auto path = metadata / "commits" / id;
    if (!fs::exists(path)) {
        writeBytes(path, data.bytes);
    }
    return id;
}

std::string Repo::loadBlob(const std::string& id) const {
    return readBytes(metadata / "blobs" / id);
}

std::string Repo::saveBlob(const std::string& content) const {
    const auto id = Utils::sha1(content);
    const auto path = metadata / "blobs" / id;
    if (!fs::exists(path)) {
        writeBytes(path, content);
    }
    return id;
}

// revision 可以是三种东西，优先级从高到低：
//   1. 标签名（精确匹配）；
//   2. 完整 40 位 ID（必须真的存在这个提交文件）；
//   3. 任意长度的前缀，多个匹配时取字典序最小的 ID。
// 只接受小写十六进制；查不到统一报 No commit with that id exists.
std::string Repo::resolve(const std::string& revision) const {
    const auto tag = state.tags.find(revision);
    if (tag != state.tags.end()) {
        return tag->second;
    }
    if (revision.empty() || revision.size() > Utils::UID_LENGTH ||
        revision.find_first_not_of("0123456789abcdef") != std::string::npos) {
        fail("No commit with that id exists.");
    }
    if (revision.size() == Utils::UID_LENGTH) {
        if (fs::is_regular_file(metadata / "commits" / revision)) {
            return revision;
        }
        fail("No commit with that id exists.");
    }
    std::string best;
    for (const auto& entry : fs::directory_iterator(metadata / "commits")) {
        const auto id = entry.path().filename().string();
        if (entry.is_regular_file() && id.compare(0, revision.size(), revision) == 0 &&
            (best.empty() || id < best)) {
            best = id;
        }
    }
    if (best.empty()) {
        fail("No commit with that id exists.");
    }
    return best;
}

bool Repo::hasWorkFile(const std::string& name) const {
    return fs::is_regular_file(fs::symlink_status(root / name));
}

std::vector<std::string> Repo::workFiles() const {
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(root)) {
        if (fs::is_regular_file(entry.symlink_status())) {
            names.push_back(entry.path().filename().string());
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string Repo::readWorkFile(const std::string& name) const {
    return readBytes(root / name);
}

// 如果目标是个符号链接，先删掉再写。
// 否则 ofstream 会顺着链接写到别处去，工作区就被写穿了。
void Repo::writeWorkFile(const std::string& name, const std::string& content) const {
    const auto path = root / name;
    if (fs::is_symlink(fs::symlink_status(path))) {
        fs::remove(path);
    }
    writeBytes(path, content);
}

void Repo::removeWorkFile(const std::string& name) const {
    if (hasWorkFile(name)) {
        fs::remove(root / name);
    }
}

// 规则从上往下扫，**最后一条匹配的规则说了算**：
// 所以 ! 反选可以把前面被忽略的文件重新捞回来。
// 规则开头的 # 注释在构造时已经丢掉，这里只处理 !、/ 前缀和通配符。
bool Repo::ignored(const std::string& name) const {
    bool ignored = false;
    for (const auto& rule : ignoreRules) {
        const bool negated = rule.front() == '!';
        std::size_t start = negated ? 1 : 0;
        if (start < rule.size() && rule[start] == '/') {
            ++start;
        }
        if (globMatches(rule, start, name)) {
            ignored = !negated;
        }
    }
    return ignored;
}

void Repo::checkUntracked(const Snapshot& target) const {
    std::set<std::string> paths;
    for (const auto& entry : target) {
        paths.insert(entry.first);
    }
    checkUntracked(paths);
}

// 只检查"这次真的会被覆盖或删除"的路径（调用者负责传对集合），
// 而不是整个目标快照——否则 merge 会被无关的未跟踪文件误伤。
// 判定：当前提交不跟踪 + 没有暂存 + 工作区里确实有 + 没被 ignore。
void Repo::checkUntracked(const std::set<std::string>& paths) const {
    const auto current = loadCommit(headId()).files;
    for (const auto& name : paths) {
        if (!current.count(name) && !state.added.count(name) && hasWorkFile(name) && !ignored(name)) {
            fail("There is an untracked file in the way; delete it, or add and commit it first.");
        }
    }
}

// 把工作区从 current 快照整体换成 target 快照：
// 先写 target 里的每个文件，再删掉 current 里多出来的文件。
// 它自己不做检查、也不碰暂存区——检查是调用者（checkout / reset / merge）的事。
void Repo::replaceWorktree(const Snapshot& current, const Snapshot& target) const {
    for (const auto& [file, blob] : target) {
        writeWorkFile(file, loadBlob(blob));
    }
    for (const auto& entry : current) {
        if (!target.count(entry.first)) {
            removeWorkFile(entry.first);
        }
    }
}

} // namespace gitlite
