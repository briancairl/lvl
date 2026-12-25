// C++ Standard Library
#include <string_view>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/process.hpp"

using namespace lvl;

namespace
{

struct ProcessTest : ::testing::Test
{
  void SetUp() override { memory::create(arena, 4UL << 20, "process"); }
  void TearDown() override { memory::destroy(arena); }
  memory::Arena arena;
};

}  // namespace

TEST_F(ProcessTest, CapturesBothStreamsAndTheExitCode)
{
  const char* argv[] = {"sh", "-c", "echo out; echo err >&2; exit 3", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, nullptr, arena, out).ok);
  EXPECT_EQ(out.exit_code, 3);
  EXPECT_EQ(out.out, "out\n");
  EXPECT_EQ(out.err, "err\n");
  EXPECT_FALSE(out.truncated);
}

TEST_F(ProcessTest, ArgumentsAreNeverParsedByAShell)
{
  // A commit message or a URL is whatever the user typed; it must arrive as one argument
  const char* argv[] = {"printf", "%s", "$(echo no); rm -rf / `x` \"q\"", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, nullptr, arena, out).ok);
  EXPECT_EQ(out.exit_code, 0);
  EXPECT_EQ(out.out, "$(echo no); rm -rf / `x` \"q\"");
}

TEST_F(ProcessTest, ExtraEnvironmentReplacesTheInheritedEntry)
{
  ::setenv("LVL_PROCESS_TEST", "inherited", 1);
  const char* env[] = {"LVL_PROCESS_TEST=given", nullptr};
  const char* argv[] = {"sh", "-c", "printf %s \"$LVL_PROCESS_TEST\"", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, env, arena, out).ok);
  EXPECT_EQ(out.out, "given");
}

TEST_F(ProcessTest, StandardInputIsEmptySoNothingWaitsOnIt)
{
  const char* argv[] = {"cat", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, nullptr, arena, out).ok);
  EXPECT_EQ(out.exit_code, 0);
  EXPECT_TRUE(out.out.empty());
}

TEST_F(ProcessTest, OutputPastTheLimitIsDroppedAndReported)
{
  const char* argv[] = {"sh", "-c", "head -c 100000 /dev/zero", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, nullptr, arena, out, nullptr, process::Limits{.out_bytes = 1000}).ok);
  EXPECT_EQ(out.exit_code, 0);
  EXPECT_EQ(out.out.size(), 1000U);
  EXPECT_TRUE(out.truncated);
}

TEST_F(ProcessTest, AProgramThatIsNotInstalledIsAStatusNotACrash)
{
  const char* argv[] = {"lvl-no-such-program-anywhere", nullptr};
  process::Output out;
  const Status s = process::run(argv, nullptr, arena, out);
  EXPECT_FALSE(s.ok);
  EXPECT_NE(s.message.view().find("not found"), std::string_view::npos);
}

TEST_F(ProcessTest, TooLittleMemoryIsAStatusNotAnAssert)
{
  memory::Arena small;
  memory::create(small, 1024, "small");
  const char* argv[] = {"true", nullptr};
  process::Output out;
  EXPECT_FALSE(process::run(argv, nullptr, small, out).ok);
  memory::destroy(small);
}

TEST_F(ProcessTest, CancellingEndsTheProgramAndWhatItStarted)
{
  jobs::Progress progress;
  progress.cancel();
  // The shell's child sleep is in the same process group, so it goes too -- otherwise the pipe
  // would stay open for the full minute and this would not return
  const char* argv[] = {"sh", "-c", "sleep 60; echo late", nullptr};
  process::Output out;
  ASSERT_TRUE(process::run(argv, nullptr, arena, out, &progress).ok);
  EXPECT_TRUE(out.cancelled);
  EXPECT_EQ(out.exit_code, -1);
  EXPECT_TRUE(out.out.empty());
}
