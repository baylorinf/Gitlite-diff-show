cmake_minimum_required(VERSION 3.10)
project(gitlite LANGUAGES CXX)

add_executable(gitlite
    main.cpp
    src/SomeObj.cpp
    src/Repository.cpp
    src/Utils.cpp
    src/Storage.cpp
    src/Commands.cpp
    src/Merge.cpp
    src/Diff.cpp)
target_include_directories(gitlite PRIVATE include)
target_compile_features(gitlite PRIVATE cxx_std_17)
set_target_properties(gitlite PROPERTIES CXX_EXTENSIONS OFF)

# ==================== ACMOJ 配置（请勿删除）====================
# ACMOJ 的 Git 评测会从仓库根目录读取名为 code 的编译产物。
# 上方必须已经通过 add_executable(gitlite ...) 创建 gitlite 目标。
add_custom_command(
    TARGET gitlite POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:gitlite>"
            "${CMAKE_SOURCE_DIR}/code"
    COMMENT "Copying gitlite executable to ACMOJ artifact: code"
    VERBATIM
)
# ================== ACMOJ 配置结束（请勿删除）==================
