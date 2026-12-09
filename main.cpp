#include <iostream>
#include <vector>
#include <string>
#include <cctype>
#include "include/SomeObj.h"
#include "include/Repository.h"
#include "include/Utils.h"

// =============================================================================
// 评测入口（课程提供，签名不能改）。
// 它只做三件事：把命令行拆成参数、按规定的顺序检查、把命令交给 SomeObj。
// 这里的检查顺序就是评测的检查顺序，README "总体要求"一节有完整说明：
//   没有命令 → 未知命令 →（init 只查参数）→ 其他命令先查目录、再查参数。
// =============================================================================

void checkCWD() {
    if (!Utils::isDirectory(Repository::getGitliteDir())) {
        Utils::exitWithMessage("Not in an initialized Gitlite directory.");
    }
}

void checkNoArgs(const std::vector<std::string>& args) {
    if (args.empty()) {
        Utils::exitWithMessage("Please enter a command.");
    }
}

void checkArgsNum(const std::vector<std::string>& args, int n) {
    if (static_cast<int>(args.size()) != n) {
        Utils::exitWithMessage("Incorrect operands.");
    }
}

// 分支名、标签名、远程名的共同规则：
// 首字符必须是字母或数字，其余只能是字母、数字、点、下划线、连字符。
// 斜杠留给程序自己生成的远程跟踪分支 origin/master。
bool isSimpleName(const std::string& name) {
    if (name.empty() || !std::isalnum(static_cast<unsigned char>(name[0]))) {
        return false;
    }
    for (char ch : name) {
        unsigned char uch = static_cast<unsigned char>(ch);
        if (!std::isalnum(uch) && ch != '.' && ch != '_' && ch != '-') {
            return false;
        }
    }
    return true;
}

void checkSimpleName(const std::string& name) {
    if (!isSimpleName(name)) {
        Utils::exitWithMessage("Incorrect operands.");
    }
}

// 工作文件名只能是根目录下的普通文件名：不能为空，不能带 / 或 \。
// 违反时按 Incorrect operands. 处理（注意不是 File does not exist.）。
void checkWorkFilename(const std::string& name) {
    if (name.empty() || name.find('/') != std::string::npos
            || name.find('\\') != std::string::npos) {
        Utils::exitWithMessage("Incorrect operands.");
    }
}

// main 是一长串 if-else 路由，本身没有业务逻辑。
// 读的时候只需要注意每条分支的检查顺序，剩下的都在 SomeObj / Repo 里。
int main(int argc, char* argv[]) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.push_back(std::string(argv[i]));
    }
    
    checkNoArgs(args);
    SomeObj bloop;
    std::string firstArg = args[0];
    
    // init 是唯一不检查 .gitlite 是否存在的命令（它负责创建），
    // 而且它先查参数数量，再判断目录，顺序与 README 一致。
    if (firstArg == "init") {
        checkArgsNum(args, 1);
        bloop.init();
    } else if (firstArg == "add-remote") {
        checkCWD();
        checkArgsNum(args, 3);
        checkSimpleName(args[1]);
        bloop.addRemote(args[1], args[2]);
    } else if (firstArg == "rm-remote") {
        checkCWD();
        checkArgsNum(args, 2);
        checkSimpleName(args[1]);
        bloop.rmRemote(args[1]);
    } else if (firstArg == "add") {
        checkCWD();
        checkArgsNum(args, 2);
        checkWorkFilename(args[1]);
        bloop.add(args[1]);
    } else if (firstArg == "commit") {
        checkCWD();
        checkArgsNum(args, 2);
        bloop.commit(args[1]);
    } else if (firstArg == "rm") {
        checkCWD();
        checkArgsNum(args, 2);
        checkWorkFilename(args[1]);
        bloop.rm(args[1]);
    } else if (firstArg == "log") {
        checkCWD();
        checkArgsNum(args, 1);
        bloop.log();
    } else if (firstArg == "global-log") {
        checkCWD();
        checkArgsNum(args, 1);
        bloop.globalLog();
    } else if (firstArg == "tag") {
        checkCWD();
        if (args.size() == 1) {
            bloop.listTags();
        } else if (args.size() == 2) {
            checkSimpleName(args[1]);
            bloop.tag(args[1]);
        } else if (args.size() == 3) {
            checkSimpleName(args[1]);
            bloop.tag(args[1], args[2]);
        } else {
            Utils::exitWithMessage("Incorrect operands.");
        }
    } else if (firstArg == "status") {
        checkCWD();
        checkArgsNum(args, 1);
        bloop.status();
    } else if (firstArg == "checkout") {
        checkCWD();
        if (args.size() == 2) {
            bloop.checkoutBranch(args[1]);
        } else if (args.size() == 3) {
            if (args[1] != "--") {
                Utils::exitWithMessage("Incorrect operands.");
            }
            checkWorkFilename(args[2]);
            bloop.checkoutFile(args[2]);
        } else if (args.size() == 4) {
            if (args[2] != "--") {
                Utils::exitWithMessage("Incorrect operands.");
            }
            checkWorkFilename(args[3]);
            bloop.checkoutFileInCommit(args[1], args[3]);
        } else {
            Utils::exitWithMessage("Incorrect operands.");
        }
    } else if (firstArg == "branch") {
        checkCWD();
        checkArgsNum(args, 2);
        checkSimpleName(args[1]);
        bloop.branch(args[1]);
    } else if (firstArg == "rm-branch") {
        checkCWD();
        checkArgsNum(args, 2);
        checkSimpleName(args[1]);
        bloop.rmBranch(args[1]);
    } else if (firstArg == "reset") {
        checkCWD();
        checkArgsNum(args, 2);
        bloop.reset(args[1]);
    } else if (firstArg == "merge") {
        checkCWD();
        checkArgsNum(args, 2);
        bloop.merge(args[1]);
    } else if (firstArg == "push") {
        checkCWD();
        checkArgsNum(args, 3);
        checkSimpleName(args[1]);
        checkSimpleName(args[2]);
        bloop.push(args[1], args[2]);
    } else if (firstArg == "fetch") {
        checkCWD();
        checkArgsNum(args, 3);
        checkSimpleName(args[1]);
        checkSimpleName(args[2]);
        bloop.fetch(args[1], args[2]);
    } else if (firstArg == "pull") {
        checkCWD();
        checkArgsNum(args, 3);
        checkSimpleName(args[1]);
        checkSimpleName(args[2]);
        bloop.pull(args[1], args[2]);
    } else if (firstArg == "diff") {
        checkCWD();
        if (args.size() == 1) {
            bloop.diff();
        } else if (args.size() == 2) {
            bloop.diffWithCommit(args[1]);
        } else if (args.size() == 3) {
            bloop.diffBetween(args[1], args[2]);
        } else {
            Utils::exitWithMessage("Incorrect operands.");
        }
    } else if (firstArg == "show") {
        checkCWD();
        if (args.size() == 1) {
            bloop.show();
        } else if (args.size() == 2) {
            bloop.show(args[1]);
        } else {
            Utils::exitWithMessage("Incorrect operands.");
        }
    } else {
        std::cout << "No command with that name exists." << std::endl;
        return 0;
    }
    
    return 0;
}
