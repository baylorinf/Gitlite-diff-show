#include "SomeObj.h"
#include "Gitlite.h"

#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

// =============================================================================
// 命令门面（Facade）。main.cpp 只认识这个类，具体逻辑都在 gitlite::Repo 里。
// 每个方法都新建一个 Repo：因为每条命令是一个新进程，
// 构造函数会从磁盘把 state 重新读进来，改完再由 Repo 自己保存。
// 这一层只做两件事：转发；把"用户输入的名字"换成"内部 ID"。
// =============================================================================

using gitlite::Repo;

// Windows 的控制台默认会把 \n 改写成 \r\n，而 diff 的输出必须逐字节精确，
// 所以这里把 stdout 切成二进制模式。Linux 上不需要这一步。
SomeObj::SomeObj() {
#ifdef _WIN32
    // Preserve the raw LF and CRLF bytes that diff writes to stdout.
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

void SomeObj::init() {
    Repo::init();
}
void SomeObj::add(const std::string& file) {
    Repo().add(file);
}
void SomeObj::commit(const std::string& message) {
    Repo().commit(message);
}
void SomeObj::rm(const std::string& file) {
    Repo().rm(file);
}
void SomeObj::log() {
    Repo().log();
}
void SomeObj::globalLog() {
    Repo().globalLog();
}
void SomeObj::listTags() {
    Repo().listTags();
}
void SomeObj::tag(const std::string& name) {
    Repo().tag(name);
}
void SomeObj::tag(const std::string& name, const std::string& revision) {
    Repo().tag(name, revision);
}
void SomeObj::status() {
    Repo().status();
}
void SomeObj::checkoutBranch(const std::string& name) {
    Repo().checkoutBranch(name);
}
// 下面几个入口的共同点：先确定"用哪个提交"，再调用同一个实现。
// 无参数的版本直接用内部 headId()，不经过 resolve，
// 避免某个"长得很像 ID 的标签"把默认的 HEAD 抢走。
void SomeObj::checkoutFile(const std::string& file) {
    Repo repo;
    repo.checkoutFile(repo.headId(), file);
}
void SomeObj::checkoutFileInCommit(const std::string& revision, const std::string& file) {
    Repo repo;
    repo.checkoutFile(repo.resolve(revision), file);
}
void SomeObj::branch(const std::string& name) {
    Repo().branch(name);
}
void SomeObj::rmBranch(const std::string& name) {
    Repo().rmBranch(name);
}
void SomeObj::reset(const std::string& revision) {
    Repo().reset(revision);
}
void SomeObj::merge(const std::string& name) {
    Repo().merge(name);
}
// 课程入口保留这些签名。本工程的 Bonus 只接入 diff 和 show。
void SomeObj::addRemote(const std::string&, const std::string&) {
    gitlite::fail("No command with that name exists.");
}
void SomeObj::rmRemote(const std::string&) {
    gitlite::fail("No command with that name exists.");
}
void SomeObj::push(const std::string&, const std::string&) {
    gitlite::fail("No command with that name exists.");
}
void SomeObj::fetch(const std::string&, const std::string&) {
    gitlite::fail("No command with that name exists.");
}
void SomeObj::pull(const std::string&, const std::string&) {
    gitlite::fail("No command with that name exists.");
}
void SomeObj::diff() {
    Repo repo;
    repo.diff(repo.headId());
}
void SomeObj::diffWithCommit(const std::string& revision) {
    Repo repo;
    repo.diff(repo.resolve(revision));
}
void SomeObj::diffBetween(const std::string& oldRevision, const std::string& newRevision) {
    Repo repo;
    const auto oldId = repo.resolve(oldRevision);
    repo.diff(oldId, repo.resolve(newRevision));
}
void SomeObj::show() {
    Repo repo;
    repo.show(repo.headId());
}
void SomeObj::show(const std::string& revision) {
    Repo repo;
    repo.show(repo.resolve(revision));
}
