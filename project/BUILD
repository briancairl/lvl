load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# A project's folder tree: where levels, tilesets, rule sets, atlases and exports belong, and how a
# file chosen from outside is copied in so the project stays self-contained.
cc_library(
    name = "paths",
    srcs = ["src/paths.cpp"],
    hdrs = ["include/lvl/project/paths.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:file",
        "//core:logging",
        "//core:memory",
        "//core:types",
    ],
)

# The project model: the data its levels share, and the index that lets a portal link to a level
# without loading it.
cc_library(
    name = "model",
    srcs = [
        "src/game_objects.cpp",
        "src/project.cpp",
    ],
    hdrs = [
        "include/lvl/project/game_objects.hpp",
        "include/lvl/project/project.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":paths",
        "//core:binary",
        "//core:file",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "//level:model",
    ],
)

# The project manifest (project.json).
cc_library(
    name = "io",
    srcs = ["src/io.cpp"],
    hdrs = ["include/lvl/project/io.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":model",
        ":paths",
        "//core:build",
        "//core:file",
        "//core:json",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "//level:io",
    ],
)

cc_test(
    name = "project_test",
    size = "small",
    srcs = ["test/project_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":io",
        ":model",
        ":paths",
        "//core:binary",
        "//level:model",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "game_objects_test",
    size = "small",
    srcs = ["test/game_objects_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":io",
        ":model",
        "//level:io",
        "//level:model",
        "@googletest//:gtest_main",
    ],
)
