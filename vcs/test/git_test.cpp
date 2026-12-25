// C++ Standard Library
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/process.hpp"
#include "lvl/vcs/git.hpp"

using namespace lvl;

namespace
{

struct GitTest : ::testing::Test
{
  void SetUp() override
  {
    memory::create(scratch, 8UL << 20, "scratch");
    memory::create(dest, 4UL << 20, "dest");
  }
  void TearDown() override
  {
    memory::destroy(dest);
    memory::destroy(scratch);
  }
  memory::Arena scratch;
  memory::Arena dest;
};

constexpr std::string_view operator""_z(const char* s, std::size_t n) { return std::string_view{s, n}; }

}  // namespace

TEST_F(GitTest, StatusHeadersAndEveryKindOfEntry)
{
  // As git prints it for a project in "games/shore/" of a larger repository
  constexpr std::string_view text = "# branch.oid c52126940c67d2973532cc49276bbade40089919\0"
                                    "# branch.head main\0"
                                    "# branch.upstream origin/main\0"
                                    "# branch.ab +2 -1\0"
                                    "1 .M N... 100644 100644 100644 7898 7898 games/shore/levels/a.json\0"
                                    "2 R. N... 100644 100644 100644 6178 6178 R100 games/shore/levels/b 2.json\0"
                                    "games/shore/levels/b.json\0"
                                    "u UU N... 100644 100644 100644 100644 1 2 3 games/shore/project.json\0"
                                    "? games/shore/tilesets/new.tileset.json\0"_z;
  vcs::Snapshot s;
  ASSERT_TRUE(vcs::parse_status(text, "games/shore/", dest, 100, s).ok);
  EXPECT_FALSE(s.initial);
  EXPECT_FALSE(s.detached);
  EXPECT_EQ(s.branch.view(), "main");
  EXPECT_EQ(s.upstream.view(), "origin/main");
  EXPECT_EQ(s.ahead, 2);
  EXPECT_EQ(s.behind, 1);
  ASSERT_EQ(s.change_count, 4U);
  EXPECT_FALSE(s.more_changes);
  EXPECT_EQ(s.changes[0].unstaged, 'M');
  EXPECT_EQ(s.changes[0].path.view(), "levels/a.json");
  EXPECT_EQ(s.changes[1].staged, 'R');
  // A path may hold spaces: it is everything after the fixed fields
  EXPECT_EQ(s.changes[1].path.view(), "levels/b 2.json");
  EXPECT_EQ(s.changes[1].from.view(), "levels/b.json");
  EXPECT_EQ(s.changes[2].staged, 'U');
  EXPECT_EQ(s.changes[2].path.view(), "project.json");
  EXPECT_EQ(s.changes[3].staged, '?');
  EXPECT_EQ(s.changes[3].path.view(), "tilesets/new.tileset.json");
}

TEST_F(GitTest, StatusOfANewRepositoryAndADetachedHead)
{
  vcs::Snapshot s;
  ASSERT_TRUE(vcs::parse_status("# branch.oid (initial)\0# branch.head master\0"_z, "", dest, 100, s).ok);
  EXPECT_TRUE(s.initial);
  EXPECT_EQ(s.branch.view(), "master");
  EXPECT_TRUE(s.upstream.empty());
  EXPECT_EQ(s.change_count, 0U);

  vcs::Snapshot d;
  ASSERT_TRUE(vcs::parse_status("# branch.oid abc\0# branch.head (detached)\0"_z, "", dest, 100, d).ok);
  EXPECT_TRUE(d.detached);
  EXPECT_TRUE(d.branch.empty());
}

TEST_F(GitTest, StatusKeepsOnlyWhatItIsAllowedAndSaysSo)
{
  constexpr std::string_view text = "? a\0? b\0? c\0"_z;
  vcs::Snapshot s;
  ASSERT_TRUE(vcs::parse_status(text, "", dest, 2, s).ok);
  EXPECT_EQ(s.change_count, 2U);
  EXPECT_TRUE(s.more_changes);
}

TEST_F(GitTest, LogRecords)
{
  constexpr std::string_view text = "1111111111111111111111111111111111111111\x1f"
                                    "1111111\x1f"
                                    "Ana\x1f"
                                    "2 hours ago\x1f"
                                    "Add the east cave\x1e\n"
                                    "2222222222222222222222222222222222222222\x1f"
                                    "2222222\x1f"
                                    "Bo\x1f"
                                    "3 days ago\x1f"
                                    "First: a\x1f in it\x1e\n";
  vcs::Snapshot s;
  ASSERT_TRUE(vcs::parse_log(text, dest, 10, s).ok);
  ASSERT_EQ(s.commit_count, 2U);
  EXPECT_EQ(s.commits[0].short_hash.view(), "1111111");
  EXPECT_EQ(s.commits[0].author.view(), "Ana");
  EXPECT_EQ(s.commits[0].when.view(), "2 hours ago");
  EXPECT_EQ(s.commits[0].subject.view(), "Add the east cave");
  EXPECT_EQ(s.commits[1].hash.view().size(), 40U);
  // The subject is the last field, so a separator in it does not cut it short
  EXPECT_EQ(s.commits[1].subject.view(), "First: a\x1f in it");
}

TEST_F(GitTest, RemotesByTheirFetchUrl)
{
  constexpr std::string_view text = "origin\tgit@github.com:me/shore.git (fetch)\n"
                                    "origin\tgit@github.com:me/shore.git (push)\n"
                                    "backup\t/mnt/disk/shore.git (fetch)\n"
                                    "backup\t/mnt/disk/shore.git (push)\n";
  vcs::Snapshot s;
  ASSERT_TRUE(vcs::parse_remotes(text, dest, 8, s).ok);
  ASSERT_EQ(s.remote_count, 2U);
  EXPECT_EQ(s.remotes[0].name.view(), "origin");
  EXPECT_EQ(s.remotes[0].url.view(), "git@github.com:me/shore.git");
  EXPECT_EQ(s.remotes[1].name.view(), "backup");
}

TEST_F(GitTest, ADestinationThatIsFullIsAStatusNotAnAssert)
{
  memory::Arena tiny;
  memory::create(tiny, 256, "tiny");
  vcs::Snapshot s;
  EXPECT_FALSE(vcs::parse_status("? a\0? b\0"_z, "", tiny, 100, s).ok);
  memory::destroy(tiny);
}

TEST_F(GitTest, OptionsAreNeverTakenFromUserText)
{
  EXPECT_FALSE(vcs::add_remote(".", "--upload-pack=x", "url", scratch).ok);
  EXPECT_FALSE(vcs::add_remote(".", "origin", "--upload-pack=touch /tmp/x", scratch).ok);
  EXPECT_FALSE(vcs::restore(".", "--orphan", scratch, nullptr).ok);
  EXPECT_FALSE(vcs::restore(".", "HEAD~1", scratch, nullptr).ok);
  EXPECT_FALSE(vcs::commit(".", "   \n", scratch, nullptr).ok);
}

namespace
{

/// A project folder inside a larger repository, with git's identity and config kept off the user's
struct Repository : GitTest
{
  void SetUp() override
  {
    GitTest::SetUp();
    const char* tmp = std::getenv("TEST_TMPDIR");
    base = std::filesystem::path{tmp == nullptr ? "/tmp" : tmp} /
      ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base / "outer" / "shore" / "levels", ec);
    ::setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    ::setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
    ::setenv("GIT_AUTHOR_NAME", "Test", 1);
    ::setenv("GIT_AUTHOR_EMAIL", "test@example.com", 1);
    ::setenv("GIT_COMMITTER_NAME", "Test", 1);
    ::setenv("GIT_COMMITTER_EMAIL", "test@example.com", 1);
    outer = (base / "outer").string();
    root = (base / "outer" / "shore").string();
    write("shore/project.json", "{}\n");
    write("shore/levels/a.json", "a\n");
  }

  void write(const std::string& relative, std::string_view text)
  {
    const std::string path = outer + "/" + relative;
    ASSERT_TRUE(file::write(path.c_str(), text.data(), text.size()).ok);
  }

  /// A shell command in the outer folder, for what the editor never does itself
  std::string sh(const std::string& command)
  {
    const std::string script = "cd '" + outer + "' && " + command;
    const char* argv[] = {"sh", "-c", script.c_str(), nullptr};
    process::Output out;
    EXPECT_TRUE(process::run(argv, nullptr, scratch, out).ok);
    EXPECT_EQ(out.exit_code, 0) << command << ": " << out.err;
    std::string text{out.out};
    memory::clear(scratch);
    return text;
  }

  vcs::Snapshot snapshot()
  {
    memory::clear(dest);
    vcs::Snapshot s;
    const Status status = vcs::read_snapshot(root, scratch, dest, s);
    EXPECT_TRUE(status.ok) << status.message;
    return s;
  }

  bool has_git() const
  {
    const char* argv[] = {"git", "--version", nullptr};
    memory::Arena a;
    memory::create(a, 2UL << 20, "probe");
    process::Output out;
    const bool ok = process::run(argv, nullptr, a, out).ok and out.exit_code == 0;
    memory::destroy(a);
    return ok;
  }

  std::filesystem::path base;
  std::string outer;
  std::string root;
};

}  // namespace

TEST_F(Repository, AFolderOutsideAnyRepositoryIsNotAnError)
{
  if (!has_git())
  {
    GTEST_SKIP() << "git is not installed";
  }
  const vcs::Snapshot s = snapshot();
  EXPECT_TRUE(s.git);
  EXPECT_FALSE(s.repository);
}

TEST_F(Repository, InitCommitAndHistoryStayInsideTheProjectFolder)
{
  if (!has_git())
  {
    GTEST_SKIP() << "git is not installed";
  }
  // The project is a folder of a larger repository, where something else is already staged
  sh("git init -q && echo code > game.cpp && git add game.cpp");
  vcs::Snapshot s = snapshot();
  ASSERT_TRUE(s.repository);
  EXPECT_EQ(s.prefix.view(), "shore/");
  EXPECT_TRUE(s.initial);
  ASSERT_EQ(s.change_count, 2U);
  EXPECT_EQ(s.changes[0].path.view(), "levels/a.json");

  ASSERT_TRUE(vcs::commit(root, "First version", scratch, nullptr).ok);
  s = snapshot();
  EXPECT_FALSE(s.initial);
  EXPECT_EQ(s.change_count, 0U);
  ASSERT_EQ(s.commit_count, 1U);
  EXPECT_EQ(s.commits[0].subject.view(), "First version");
  // The code outside the project was not swept into the commit, and is still staged
  EXPECT_EQ(sh("git show --name-only --format= HEAD"), "shore/levels/a.json\nshore/project.json\n");
  EXPECT_EQ(sh("git diff --cached --name-only"), "game.cpp\n");
}

TEST_F(Repository, InitIgnoresTheArtifactsFolder)
{
  if (!has_git())
  {
    GTEST_SKIP() << "git is not installed";
  }
  std::error_code ec;
  std::filesystem::create_directories(base / "outer" / "shore" / "artifacts", ec);
  write("shore/artifacts/map.png", "png");
  ASSERT_TRUE(vcs::init(root, true, scratch).ok);
  const vcs::Snapshot s = snapshot();
  ASSERT_TRUE(s.repository);
  EXPECT_EQ(s.prefix.view(), "");
  for (std::size_t i = 0; i < s.change_count; ++i)
  {
    EXPECT_NE(s.changes[i].path.view().substr(0, 10), "artifacts/");
  }
  EXPECT_EQ(s.change_count, 3U);  // .gitignore, project.json, levels/a.json
}

TEST_F(Repository, PushSetsAnUpstreamThenFollowsIt)
{
  if (!has_git())
  {
    GTEST_SKIP() << "git is not installed";
  }
  const std::string remote = (base / "remote.git").string();
  ASSERT_TRUE(vcs::init_bare(remote, scratch).ok);
  ASSERT_TRUE(vcs::init(root, false, scratch).ok);
  ASSERT_TRUE(vcs::add_remote(root, "origin", remote, scratch).ok);
  vcs::Snapshot s = snapshot();
  ASSERT_EQ(s.remote_count, 1U);
  EXPECT_EQ(s.remotes[0].url.view(), remote);

  FixedString<512> summary;
  // Nothing to push before the first version
  EXPECT_FALSE(vcs::push(root, s, "origin", scratch, nullptr, summary).ok);
  ASSERT_TRUE(vcs::commit(root, "First", scratch, nullptr).ok);
  s = snapshot();
  const Status pushed = vcs::push(root, s, "origin", scratch, nullptr, summary);
  ASSERT_TRUE(pushed.ok) << pushed.message;
  EXPECT_FALSE(summary.empty());
  s = snapshot();
  EXPECT_FALSE(s.upstream.empty());
  EXPECT_EQ(s.ahead, 0);

  write("shore/levels/a.json", "changed\n");
  ASSERT_TRUE(vcs::commit(root, "Second", scratch, nullptr).ok);
  s = snapshot();
  EXPECT_EQ(s.ahead, 1);
  ASSERT_TRUE(vcs::push(root, s, "", scratch, nullptr, summary).ok);
  s = snapshot();
  EXPECT_EQ(s.ahead, 0);
  EXPECT_EQ(s.commit_count, 2U);
}

TEST_F(Repository, RestorePutsTheFilesBackAsChangesToCommit)
{
  if (!has_git())
  {
    GTEST_SKIP() << "git is not installed";
  }
  ASSERT_TRUE(vcs::init(root, false, scratch).ok);
  ASSERT_TRUE(vcs::commit(root, "First", scratch, nullptr).ok);
  write("shore/levels/a.json", "edited\n");
  write("shore/levels/b.json", "new level\n");
  ASSERT_TRUE(vcs::commit(root, "Second", scratch, nullptr).ok);
  vcs::Snapshot s = snapshot();
  ASSERT_EQ(s.commit_count, 2U);
  const FixedString<41> first = s.commits[1].hash;

  // Refused while something is uncommitted, since it would be lost
  write("shore/levels/a.json", "unsaved work\n");
  EXPECT_FALSE(vcs::restore(root, first.view(), scratch, nullptr).ok);
  sh("cd shore && git checkout -- levels/a.json");

  ASSERT_TRUE(vcs::restore(root, first.view(), scratch, nullptr).ok);
  EXPECT_EQ(sh("cat shore/levels/a.json"), "a\n");
  EXPECT_FALSE(std::filesystem::exists(base / "outer" / "shore" / "levels" / "b.json"));
  // History is untouched; the restore is a change waiting to be committed
  s = snapshot();
  EXPECT_EQ(s.commit_count, 2U);
  EXPECT_GT(s.change_count, 0U);
  ASSERT_TRUE(vcs::commit(root, "Back to the first", scratch, nullptr).ok);
  EXPECT_EQ(snapshot().commit_count, 3U);
}
