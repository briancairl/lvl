load("@rules_cc//cc:cc_library.bzl", "cc_library")

package(default_visibility = ["//visibility:public"])

# Header-only: the MINIAUDIO_IMPLEMENTATION translation unit lives in //audio (audio/src/miniaudio.cpp).
cc_library(
    name = "miniaudio",
    hdrs = ["miniaudio.h"],
    includes = ["."],
    linkopts = select({
        "@platforms//os:emscripten": [],
        "//conditions:default": [
            "-ldl",
            "-lm",
            "-lpthread",
        ],
    }),
)
