load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# What characters say to each other: a dialogue, its file, what can be done to it, and undoing that
cc_library(
    name = "dialogue",
    srcs = [
        "src/dialogue.cpp",
        "src/dialogue_io.cpp",
        "src/history.cpp",
    ],
    hdrs = [
        "include/lvl/dialogue/dialogue.hpp",
        "include/lvl/dialogue/dialogue_io.hpp",
        "include/lvl/dialogue/history.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:file",
        "//core:json",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "//level:model",
    ],
)

cc_test(
    name = "dialogue_test",
    size = "small",
    srcs = ["test/dialogue_test.cpp"],
    copts = LVL_COPTS,
    data = [
        "test/data/gifts.dialogue.json",
        "test/data/keeper.dialogue.json",
    ],
    deps = [
        ":dialogue",
        "//core:file",
        "//core:json",
        "//core:memory",
        "@googletest//:gtest_main",
    ],
)
