#ifndef UTILS_H
#define UTILS_H

#include <string>
#include <vector>
#include <fstream>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <sys/stat.h>
#include <cstdint>
#include <iomanip>

// =============================================================================
// 课程提供的工具库（SHA-1、二进制读写、目录枚举、错误退出）。
// 写项目时优先用这里的函数，不要自己在操作系统层再实现一遍（README 第 6 条）。
// 平常只需要知道 Utils::sha1 / readContentsAsString / writeContents /
// plainFilenamesIn / exitWithMessage 这几个就够用了。
// =============================================================================

namespace SHA1 {
    class SHA {
    private:
        typedef uint8_t BYTE;
        typedef uint32_t WORD;
        WORD A, B, C, D, E;
        std::vector<WORD> Word;
        void reset();
        std::string padding(std::string message);
        inline WORD charToWord(char ch);
        WORD shiftLeft(WORD x, int n);
        WORD kt(int t);
        WORD ft(int t, WORD B, WORD C, WORD D);
        void getWord(const std::string& message, std::size_t index);
    public:
        SHA();
        std::string sha(std::string message);
    };
    extern SHA sha;
    std::string sha1(std::string message);
    std::string sha1(std::string s1, std::string s2);
    std::string sha1(std::string s1, std::string s2, std::string s3, std::string s4);
}

// 静态工具类：全部函数都是 static，直接 Utils::xxx 调用，不需要创建对象。
class Utils {
public:
    static const int UID_LENGTH = 40;

    // SHA-1 hash functions
    static std::string sha1(const std::string& s1);
    static std::string sha1(const std::string& s1, const std::string& s2);
    static std::string sha1(const std::string& s1, const std::string& s2, 
                          const std::string& s3, const std::string& s4);
    static std::string sha1(const std::vector<unsigned char>& data);

    // File operations
    static bool restrictedDelete(const std::string& filepath);
    static std::vector<unsigned char> readContents(const std::string& filepath);
    static std::string readContentsAsString(const std::string& filepath);
    static void writeContents(const std::string& filepath, const std::string& content);
    static void writeContents(const std::string& filepath, const std::vector<unsigned char>& content);

    // Directory operations
    static std::vector<std::string> plainFilenamesIn(const std::string& dirPath);
    static std::string join(const std::string& first, const std::string& second);
    static std::string join(const std::string& first, const std::string& second, const std::string& third);

    // Serialization (simplified for basic types)
    static std::vector<unsigned char> serialize(const std::string& obj);

    // Message and error reporting
    static void message(const std::string& msg);
    static void exitWithMessage(const std::string& msg);

    // File existence check
    static bool exists(const std::string& path);
    static bool isFile(const std::string& path);
    static bool isDirectory(const std::string& path);
    static bool createDirectories(const std::string& path);
};

#endif // UTILS_H
