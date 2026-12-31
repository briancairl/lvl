load("@rules_cc//cc:cc_binary.bzl", "cc_binary")
load("@rules_cc//cc:cc_library.bzl", "cc_library")
load("@rules_cc//cc:cc_test.bzl", "cc_test")
load("//bazel:copts.bzl", "LVL_COPTS")

package(default_visibility = ["//visibility:public"])

# What can be done to a song: its file, its notes, its elements and wires, and undoing any of it. The
# song itself, and the playing of it, is @lvl_sound's.
cc_library(
    name = "song",
    srcs = [
        "src/history.cpp",
        "src/notes.cpp",
        "src/song_edit.cpp",
        "src/song_io.cpp",
    ],
    hdrs = [
        "include/lvl/audio/history.hpp",
        "include/lvl/audio/notes.hpp",
        "include/lvl/audio/song_edit.hpp",
        "include/lvl/audio/song_io.hpp",
    ],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:file",
        "//core:json",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "@lvl_sound//sound",
    ],
)

# A soundfont cut down to the instruments that are used
cc_library(
    name = "font_trim",
    srcs = ["src/font_trim.cpp"],
    hdrs = ["include/lvl/audio/font_trim.hpp"],
    copts = LVL_COPTS,
    strip_include_prefix = "include",
    deps = [
        "//core:logging",
        "//core:memory",
        "@lvl_sound//sound",
    ],
)

# What is heard: the song being edited, single notes and sounds, and recorded files
cc_library(
    name = "output",
    srcs = [
        "src/miniaudio.cpp",
        "src/output.cpp",
        "src/vorbis_heap.hpp",
    ],
    hdrs = ["include/lvl/audio/output.hpp"],
    copts = LVL_COPTS,
    implementation_deps = [
        "@miniaudio",
        "@stb//:vorbis",
    ],
    strip_include_prefix = "include",
    deps = [
        ":song",
        "//core:file",
        "//core:logging",
        "//core:memory",
        "//core:types",
        "@lvl_sound//sound",
    ],
)

[
    cc_test(
        name = name + "_test",
        size = "small",
        srcs = [
            "test/fixtures.hpp",
            "test/%s_test.cpp" % name,
        ],
        copts = LVL_COPTS,
        data = ["test/data/sine.ogg"],
        deps = [
            ":font_trim",
            ":output",
            ":song",
            "//core:file",
            "//core:json",
            "//core:memory",
            "@googletest//:gtest_main",
            "@lvl_sound//sound",
        ],
    )
    for name in [
        "font_trim",
        "output",
        "song",
    ]
]

# Soundfonts are not ours to ship, so the editor's scripted session is given one of plain tones
cc_binary(
    name = "make_font",
    testonly = True,
    srcs = [
        "test/fixtures.hpp",
        "test/make_font.cpp",
    ],
    copts = LVL_COPTS,
    visibility = ["//editor:__pkg__"],
    deps = [
        "//core:file",
        "//core:memory",
        "//core:types",
        "@googletest//:gtest",
        "@lvl_sound//sound",
    ],
)
