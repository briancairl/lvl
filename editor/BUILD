load("@emsdk//emscripten_toolchain:wasm_rules.bzl", "wasm_cc_binary")
load("@rules_cc//cc:cc_binary.bzl", "cc_binary")
load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("@rules_shell//shell:sh_test.bzl", "sh_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# Undo/redo by layer snapshots (UI-independent, unit tested).
cc_library(
    name = "undo",
    srcs = ["src/undo.cpp"],
    hdrs = ["include/lvl/editor/undo.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:logging",
        "//core:memory",
        "//level:model",
    ],
)

# UI style profiles (ImGuiStyle <-> JSON), and where per-user settings files live.
cc_library(
    name = "style",
    srcs = [
        "src/config.cpp",
        "src/style.cpp",
    ],
    hdrs = [
        "include/lvl/editor/config.hpp",
        "include/lvl/editor/style.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:build",
        "//core:file",
        "//core:json",
        "//core:types",
        "@imgui",
    ],
)

# Background jobs (UI-independent).
cc_library(
    name = "jobs",
    srcs = ["src/jobs.cpp"],
    hdrs = ["include/lvl/editor/jobs.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//audio:font_file",
        "//core:image",
        "//core:jobs",
        "//level:io",
        "//level:model",
        "//procgen",
        "//project:io",
        "//project:model",
        "//project:paths",
        "//render",
        "//vcs:git",
    ],
)

# The editor UI (Dear ImGui on GLFW + OpenGL3 / WebGL2).
cc_library(
    name = "editor",
    srcs = [
        "src/adjacency.cpp",
        "src/app.cpp",
        "src/behavior_fields.cpp",
        "src/behavior_graph.cpp",
        "src/behaviors.cpp",
        "src/behaviors.hpp",
        "src/boxes.cpp",
        "src/deletion.cpp",
        "src/dialogue_graph.cpp",
        "src/dialogues.cpp",
        "src/dialogues.hpp",
        "src/file_dialog.cpp",
        "src/font_tool.cpp",
        "src/game_object_fields.cpp",
        "src/game_object_list.cpp",
        "src/game_objects.cpp",
        "src/generate.cpp",
        "src/icon.hpp",
        "src/internal.hpp",
        "src/mask_brush.hpp",
        "src/layout.cpp",
        "src/neighbors.cpp",
        "src/panels.cpp",
        "src/platform.cpp",
        "src/recent.cpp",
        "src/piano_roll.cpp",
        "src/selection.cpp",
        "src/song_curve.cpp",
        "src/song_game.cpp",
        "src/song_graph.cpp",
        "src/songs.cpp",
        "src/songs.hpp",
        "src/sound.cpp",
        "src/animation.cpp",
        "src/split.cpp",
        "src/sprite_mask.cpp",
        "src/sprite_paint.cpp",
        "src/sprite_paint.hpp",
        "src/sprite_split.cpp",
        "src/sprites.cpp",
        "src/squash.cpp",
        "src/weather.cpp",
        "src/version.cpp",
        "src/viewport.cpp",
        "src/web.cpp",
    ],
    hdrs = [
        "include/lvl/editor/app.hpp",
        "include/lvl/editor/platform.hpp",
        "include/lvl/editor/web.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        ":jobs",
        ":style",
        ":undo",
        "//audio:font_file",
        "//audio:output",
        "//audio:song",
        "//behavior",
        "//core:file",
        "//core:json",
        "//core:logging",
        "//core:types",
        "//dialogue",
        "//level:io",
        "//level:model",
        "//procgen",
        "//project:io",
        "//project:model",
        "//project:paths",
        "//render",
        "//vcs:git",
        "@imgui",
        "@imgui//:backend_glfw_opengl3",
        "@imgui_file_dialog",
    ],
)

cc_binary(
    name = "lvl",
    srcs = ["main.cpp"],
    copts = LVL_COPTS,
    # Web: link with WebAssembly exceptions for ImGuiFileDialog (see //third_party:imgui_file_dialog.BUILD)
    features = ["wasm_exceptions"],
    linkopts = select({
        "@platforms//os:emscripten": [
            "--oformat=html",
            "--shell-file=$(location //platform/web:shell.html)",
            "-sALLOW_MEMORY_GROWTH=1",
            "-sMAXIMUM_MEMORY=4GB",
            "-sINITIAL_MEMORY=64MB",
            "-sSTACK_SIZE=4MB",
            "-sEXPORTED_RUNTIME_METHODS=FS",
            "-sFORCE_FILESYSTEM=1",
        ],
        "//conditions:default": [],
    }),
    additional_linker_inputs = select({
        "@platforms//os:emscripten": ["//platform/web:shell.html"],
        "//conditions:default": [],
    }),
    deps = [
        ":editor",
        "//core:build",
        "//core:logging",
    ],
)

# `bazel build //editor:web` -> bazel-bin/editor/web/lvl.{html,js,wasm}
wasm_cc_binary(
    name = "web",
    cc_target = ":lvl",
    outputs = [
        "web/lvl.html",
        "web/lvl.js",
        "web/lvl.wasm",
    ],
    tags = ["manual"],
)

cc_test(
    name = "jobs_test",
    size = "small",
    srcs = ["test/jobs_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":jobs",
        "//project:model",
        "//project:paths",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "style_test",
    size = "small",
    srcs = ["test/style_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":style",
        "//core:file",
        "//core:memory",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "undo_test",
    size = "small",
    srcs = ["test/undo_test.cpp"],
    copts = LVL_COPTS,
    deps = [
        ":undo",
        "@googletest//:gtest_main",
    ],
)

# Boots the editor (under a virtual X server if there is no display), builds the demo level
# (heightmap + WFC + atlas reload job) and exits after a few hundred frames.
sh_test(
    name = "up_down_test",
    size = "medium",
    srcs = ["test/up_down_test.sh"],
    args = [
        "$(rootpath :lvl)",
        "$(rootpath test/tsan.supp)",
        "$(rootpath //audio:make_font)",
    ],
    data = [
        "test/tsan.supp",
        ":lvl",
        "//audio:make_font",
    ],
    tags = ["display"],
)
