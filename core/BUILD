load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "build",
    hdrs = ["include/lvl/core/build.hpp"],
    strip_include_prefix = "include",
)

cc_library(
    name = "types",
    hdrs = [
        "include/lvl/core/fixed_string.hpp",
        "include/lvl/core/text.hpp",
        "include/lvl/core/visitor.hpp",
    ],
    strip_include_prefix = "include",
)

cc_library(
    name = "logging",
    srcs = ["src/logging.cpp"],
    hdrs = [
        "include/lvl/core/format.hpp",
        "include/lvl/core/logging.hpp",
        "include/lvl/core/status.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [":types"],
)

cc_test(
    name = "build_test",
    size = "small",
    srcs = ["test/build_test.cpp"],
    copts = LVL_COPTS,
    deps = [":build", "@googletest//:gtest_main"],
)

cc_test(
    name = "logging_test",
    size = "small",
    srcs = ["test/logging_test.cpp"],
    copts = LVL_COPTS,
    deps = [":logging", ":types", "@googletest//:gtest_main"],
)

cc_library(
    name = "memory",
    srcs = ["src/memory.cpp"],
    hdrs = ["include/lvl/core/memory.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [":logging"],
)

cc_test(
    name = "memory_test",
    size = "small",
    srcs = ["test/memory_test.cpp"],
    copts = LVL_COPTS,
    deps = [":memory", "@googletest//:gtest_main"],
)

cc_library(
    name = "file",
    srcs = ["src/file.cpp"],
    hdrs = ["include/lvl/core/file.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":logging",
        ":memory",
    ],
)

cc_library(
    name = "json",
    srcs = ["src/json.cpp"],
    hdrs = ["include/lvl/core/json.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":file",
        ":logging",
        ":memory",
        "@nlohmann_json//:json",
    ],
)

# The cells of large grids, in a binary file that JSON links to.
cc_library(
    name = "grid_blob",
    srcs = ["src/grid_blob.cpp"],
    hdrs = ["include/lvl/core/grid_blob.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":file",
        ":json",
        ":logging",
        ":types",
    ],
)

cc_test(
    name = "grid_blob_test",
    size = "small",
    srcs = ["test/grid_blob_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":file",
        ":grid_blob",
        ":json",
        ":memory",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "binary",
    hdrs = ["include/lvl/core/binary.hpp"],
    strip_include_prefix = "include",
    deps = [
        ":build",
        ":file",
        ":memory",
        "@bitsery",
    ],
)

cc_test(
    name = "serialization_test",
    size = "small",
    srcs = ["test/serialization_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":binary",
        ":file",
        ":json",
        ":memory",
        "@googletest//:gtest_main",
    ],
)

# Proves JSON parse/edit/dump draws only from the JSON arena (needs the nlohmann patch); separate
# binary because it replaces global operator new to count heap allocations.
cc_test(
    name = "json_memory_test",
    size = "small",
    srcs = ["test/json_memory_test.cpp"],
    copts = LVL_COPTS,
    # The replaced operator new/delete pair malloc/free, which ASan would report as a mismatch
    env = {"ASAN_OPTIONS": "alloc_dealloc_mismatch=0"},
    deps = [
        ":json",
        ":memory",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "jobs",
    srcs = ["src/jobs.cpp"],
    hdrs = [
        "include/lvl/core/jobs.hpp",
        "include/lvl/core/random.hpp",
    ],
    copts = LVL_COPTS,
    linkopts = select({
        "@platforms//os:emscripten": [],
        "//conditions:default": ["-lpthread"],
    }),
    strip_include_prefix = "include",
    deps = [
        ":logging",
        ":types",
    ],
)

cc_library(
    name = "image",
    srcs = ["src/image.cpp"],
    hdrs = ["include/lvl/core/image.hpp"],
    copts = LVL_COPTS + [
        # stb implementation code
        "-Wno-unused-function",
        "-Wno-sign-compare",
        "-Wno-unused-parameter",
        "-Wno-implicit-fallthrough",
    ],
    strip_include_prefix = "include",
    deps = [
        ":file",
        ":logging",
        ":memory",
        "@stb//:image",
        "@stb//:image_resize",
        "@stb//:image_write",
    ],
)

cc_test(
    name = "jobs_test",
    size = "small",
    srcs = ["test/jobs_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":jobs",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "image_test",
    size = "small",
    srcs = ["test/image_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":image",
        "@googletest//:gtest_main",
    ],
)

# Running another program (git) from an argument vector and capturing its output into an arena.
cc_library(
    name = "process",
    srcs = ["src/process.cpp"],
    hdrs = ["include/lvl/core/process.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":jobs",
        ":logging",
        ":memory",
    ],
)

cc_test(
    name = "process_test",
    size = "small",
    srcs = ["test/process_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":process",
        "@googletest//:gtest_main",
    ],
)
