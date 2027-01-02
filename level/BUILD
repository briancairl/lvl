load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# The level document model: grid layers, tilesets, catalogs, seasons, WFC and auto-tiling rules,
# objects (EnTT).
cc_library(
    name = "model",
    srcs = [
        "src/accumulation.cpp",
        "src/auto_tile_rules.cpp",
        "src/step_rules.cpp",
        "src/frame_edit.cpp",
        "src/sprite_ground.cpp",
        "src/game_object.cpp",
        "src/layer.cpp",
        "src/level.cpp",
        "src/merge.cpp",
        "src/objects.cpp",
        "src/sprite.cpp",
        "src/squash.cpp",
        "src/squash_common.hpp",
        "src/weather.cpp",
        "src/tileset.cpp",
        "src/types.cpp",
        "src/wfc_rules.cpp",
    ],
    hdrs = [
        "include/lvl/level/accumulation.hpp",
        "include/lvl/level/auto_tile_rules.hpp",
        "include/lvl/level/step_rules.hpp",
        "include/lvl/level/frame_edit.hpp",
        "include/lvl/level/game_object.hpp",
        "include/lvl/level/grid.hpp",
        "include/lvl/level/layer.hpp",
        "include/lvl/level/level.hpp",
        "include/lvl/level/merge.hpp",
        "include/lvl/level/objects.hpp",
        "include/lvl/level/sprite.hpp",
        "include/lvl/level/sprite_ground.hpp",
        "include/lvl/level/squash.hpp",
        "include/lvl/level/weather.hpp",
        "include/lvl/level/tileset.hpp",
        "include/lvl/level/types.hpp",
        "include/lvl/level/wfc_rules.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:binary",
        "//core:image",
        "//core:json",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "@entt",
    ],
)

# Level/tileset/WFC/path files, JSON and binary, with parallel layer encode/decode.
cc_library(
    name = "io",
    srcs = [
        "src/io.cpp",
        "src/io_binary.cpp",
        "src/io_common.hpp",
        "src/io_game_object.cpp",
        "src/io_json.cpp",
        "src/io_sprite.cpp",
    ],
    hdrs = ["include/lvl/level/io.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":model",
        "//core:binary",
        "//core:build",
        "//core:file",
        "//core:grid_blob",
        "//core:jobs",
        "//core:json",
        "//core:types",
        "//project:model",
        "//project:paths",
    ],
)

cc_test(
    name = "model_test",
    size = "small",
    srcs = ["test/model_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":model",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "accumulation_test",
    size = "small",
    srcs = ["test/accumulation_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":model",
        "//core:image",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "sprite_ground_test",
    size = "small",
    srcs = ["test/sprite_ground_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":model",
        "//core:image",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "merge_test",
    size = "small",
    srcs = ["test/merge_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":model",
        "//core:image",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "io_test",
    size = "small",
    srcs = ["test/io_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":io",
        ":model",
        "//core:file",
        "//core:grid_blob",
        "//project:model",
        "//project:paths",
        "@googletest//:gtest_main",
    ],
)
