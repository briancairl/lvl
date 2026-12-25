load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# A project's version history, kept in git: a thin, typed layer over the git the user has
# installed, limited to the project folder.
cc_library(
    name = "git",
    srcs = ["src/git.cpp"],
    hdrs = ["include/lvl/vcs/git.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:file",
        "//core:jobs",
        "//core:logging",
        "//core:memory",
        "//core:process",
        "//core:types",
    ],
)

cc_test(
    name = "git_test",
    size = "small",
    srcs = ["test/git_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":git",
        "//core:file",
        "//core:process",
        "@googletest//:gtest_main",
    ],
)
