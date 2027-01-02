load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# What objects do by themselves: a behavior, its file, what can be done to it, and undoing that
cc_library(
    name = "behavior",
    srcs = [
        "src/behavior.cpp",
        "src/behavior_io.cpp",
        "src/history.cpp",
    ],
    hdrs = [
        "include/lvl/behavior/behavior.hpp",
        "include/lvl/behavior/behavior_io.hpp",
        "include/lvl/behavior/history.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:file",
        "//core:json",
        "//core:logging",
        "//core:memory",
        "//core:types",
    ],
)

cc_test(
    name = "behavior_test",
    size = "small",
    srcs = ["test/behavior_test.cpp"],
    copts = LVL_COPTS,
    data = [
        "test/data/archer.behavior.json",
    ],
    deps = [
        ":behavior",
        "//core:file",
        "//core:json",
        "//core:memory",
        "@googletest//:gtest_main",
    ],
)
