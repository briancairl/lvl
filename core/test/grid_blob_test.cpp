/**
 * @copyright 2026-present Brian Cairl
 *
 * @file grid_blob_test.cpp
 *
 * Grids in binary files: a file put together by hand, which briancairl/gft tests its reader against as well, that
 * what is written is what is read, that whatever can be wrong with a link or a file is said, and which files are
 * removed.
 */

// C++ Standard Library
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// GTest
#include <gtest/gtest.h>

// LVL
#include "lvl/core/file.hpp"
#include "lvl/core/grid_blob.hpp"
#include "lvl/core/json.hpp"
#include "lvl/core/memory.hpp"

using namespace lvl;
using namespace lvl::grid_blob;

namespace
{

/// 4x4 of u8 as runs, 2x2 of i32 and 2x1 of f32 as they are
constexpr unsigned char kByHand[] = {
  0x47, 0x52, 0x49, 0x44, 0x01, 0x00, 0x00, 0x00, 0x37, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // header
  0x07, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x00,  // runs
  0xff, 0xff, 0xff, 0xff, 0x01, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,  // i32
  0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0xa0, 0xbf,  // f32
};
constexpr const char* kRunsLink =
  R"({"blob":"by_hand.grid","bytes":15,"checksum":"2f8748e7","encoding":"runs","offset":16,"size":[4,4],"type":"u8"})";
constexpr const char* kCellsLink =
  R"({"blob":"by_hand.grid","bytes":16,"checksum":"1706ff30","encoding":"raw","offset":31,"size":[2,2],"type":"i32"})";
constexpr const char* kFloatsLink =
  R"({"blob":"by_hand.grid","bytes":8,"checksum":"b38ae2ca","encoding":"raw","offset":47,"size":[2,1],"type":"f32"})";

const std::vector<std::uint8_t> kBytes{7, 7, 7, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255};
const std::vector<std::int32_t> kIntegers{-1, 65537, 2, -1};
const std::vector<float> kFloats{0.5F, -1.25F};

class GridBlob : public ::testing::Test
{
protected:
  void SetUp() override
  {
    memory::create(arena, 1UL << 20, "json");
    folder =
      std::string{::testing::TempDir()} + "grids_" + ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    put("by_hand.grid", std::string{std::begin(kByHand), std::end(kByHand)});
  }

  void TearDown() override
  {
    std::filesystem::remove_all(folder);
    memory::destroy(arena);
  }

  [[nodiscard]] std::string at(const std::string& name) const { return folder + "/" + name; }
  void put(const std::string& name, const std::string& bytes) const
  {
    std::ofstream{at(name), std::ios::binary | std::ios::trunc} << bytes;
  }
  [[nodiscard]] std::string get(const std::string& name) const
  {
    std::ifstream in{at(name), std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, {}};
  }

  Status parse(const std::string& text, Link& link)
  {
    json::Installation installation{arena};
    json::Scope scope;
    Json j;
    LVL_RETURN_IF_ERROR(json::parse(text, j));
    return load(j, link);
  }

  std::string dump(const Link& link)
  {
    json::Installation installation{arena};
    json::Scope scope;
    Json j;
    save(j, link);
    const JsonString text = json::dump(j, -1);
    return {text.data(), text.size()};
  }

  template <typename T> Status read_all(const std::string& text, std::vector<T>& out)
  {
    Link link;
    LVL_RETURN_IF_ERROR(parse(text, link));
    out.assign(static_cast<std::size_t>(link.width * link.height), T{});
    return read(at("level.json").c_str(), link, out.data());
  }

  memory::Arena arena;
  std::string folder;
};

template <typename T> auto bits_of(const std::vector<T>& cells, int width)
{
  return [&cells, width](int x, int y) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &cells[static_cast<std::size_t>(y * width + x)], sizeof(T));
    return bits;
  };
}

std::string with(std::string text, const std::string& from, const std::string& to)
{
  const auto at = text.find(from);
  EXPECT_NE(at, std::string::npos) << from;
  return text.replace(at, from.size(), to);
}

}  // namespace

TEST_F(GridBlob, AFilePutTogetherByHandIsReadAsItIsMeant)
{
  std::vector<std::uint8_t> bytes;
  Status s = read_all(kRunsLink, bytes);
  ASSERT_TRUE(s.ok) << s;
  EXPECT_EQ(bytes, kBytes);
  std::vector<std::int32_t> integers;
  s = read_all(kCellsLink, integers);
  ASSERT_TRUE(s.ok) << s;
  EXPECT_EQ(integers, kIntegers);
  std::vector<float> floats;
  s = read_all(kFloatsLink, floats);
  ASSERT_TRUE(s.ok) << s;
  EXPECT_EQ(floats, kFloats);
}

TEST_F(GridBlob, AndIsWhatIsWrittenOfTheSameGrids)
{
  Link links[3];
  measure(links[0], Type::kU8, 4, 4, bits_of(kBytes, 4));
  measure(links[1], Type::kI32, 2, 2, bits_of(kIntegers, 2));
  measure(links[2], Type::kF32, 2, 1, bits_of(kFloats, 2));
  std::uint64_t size = kHeaderBytes;
  for (Link& link : links)
  {
    link.blob = "by_hand.grid";
    link.offset = size;
    size += link.bytes;
  }
  file::Writer writer;
  ASSERT_TRUE(writer.open(at("written.grid").c_str()).ok);
  write_header(writer, size);
  write(writer, links[0], bits_of(kBytes, 4));
  write(writer, links[1], bits_of(kIntegers, 2));
  write(writer, links[2], bits_of(kFloats, 2));
  ASSERT_TRUE(writer.commit().ok);
  EXPECT_EQ(get("written.grid"), get("by_hand.grid"));
  EXPECT_EQ(dump(links[0]), kRunsLink);
  EXPECT_EQ(dump(links[1]), kCellsLink);
  EXPECT_EQ(dump(links[2]), kFloatsLink);
}

TEST_F(GridBlob, WhatIsLongerThanABlockIsReadWhole)
{
  // Runs of every length up to a few hundred, then cells that are all different
  std::vector<std::uint16_t> runs;
  for (std::uint16_t n = 1; n < 300; ++n)
  {
    runs.insert(runs.end(), n * 7U, n);
  }
  std::vector<std::uint16_t> noise;
  for (std::uint32_t i = 0; i < 30000; ++i)
  {
    noise.push_back(static_cast<std::uint16_t>(i * 7919U));
  }
  for (const auto& [cells, encoding] : {std::pair{runs, Encoding::kRuns}, std::pair{noise, Encoding::kRaw}})
  {
    const int width = static_cast<int>(cells.size());
    Link link;
    measure(link, Type::kU16, width, 1, bits_of(cells, width));
    EXPECT_EQ(link.encoding, encoding);
    link.blob = "long.grid";
    link.offset = kHeaderBytes;
    file::Writer writer;
    ASSERT_TRUE(writer.open(at("long.grid").c_str()).ok);
    write_header(writer, kHeaderBytes + link.bytes);
    write(writer, link, bits_of(cells, width));
    ASSERT_TRUE(writer.commit().ok);
    std::vector<std::uint16_t> out;
    const Status s = read_all(dump(link), out);
    ASSERT_TRUE(s.ok) << s;
    EXPECT_EQ(out, cells);
  }
}

TEST_F(GridBlob, ALinkThatCannotBeIsRefused)
{
  const std::pair<const char*, const char*> kWrong[] = {
    {R"("blob":"by_hand.grid",)", ""},
    {R"("bytes":15,)", ""},
    {R"("checksum":"2f8748e7",)", ""},
    {R"("encoding":"runs",)", ""},
    {R"("offset":16,)", ""},
    {R"("size":[4,4],)", ""},
    {R"(,"type":"u8")", ""},
    {"by_hand.grid", "../by_hand.grid"},
    {"by_hand.grid", "a\\\\b.grid"},
    {"by_hand.grid", ".."},
    {"by_hand.grid", ""},
    {"2f8748e7", "2F8748E7"},
    {"2f8748e7", "2f8748e"},
    {"runs", "zip"},
    {"u8", "u32"},
    {"[4,4]", "[4,0]"},
    {"[4,4]", "[4]"},
    {"15", "14"},
    {"15", "0"},
    {"15", "-5"},
    {"runs", "raw"},
  };
  for (const auto& [from, to] : kWrong)
  {
    Link link;
    EXPECT_FALSE(parse(with(kRunsLink, from, to), link).ok) << from << " -> " << to;
  }
  Link link;
  EXPECT_FALSE(parse("[1, 2]", link).ok);
  // What means nothing here is no reason to
  EXPECT_TRUE(parse(with(kRunsLink, R"("type")", R"("note":["for", "later"],"type")"), link).ok);
}

TEST_F(GridBlob, AFileThatIsNotWhatWasLinkedToIsRefused)
{
  const std::string good = get("by_hand.grid");
  std::vector<std::uint8_t> cells;
  const auto fails_with = [&](const std::string& link, const char* what) {
    const Status s = read_all(link, cells);
    EXPECT_FALSE(s.ok) << what;
    EXPECT_NE(s.message.view().find(what), std::string_view::npos) << s;
    EXPECT_NE(s.message.view().find(".grid"), std::string_view::npos) << s;
  };
  const auto broken = [&](std::size_t at, char byte, const char* what) {
    std::string bytes = good;
    bytes[at] = byte;
    put("by_hand.grid", bytes);
    fails_with(kRunsLink, what);
  };
  fails_with(with(kRunsLink, "by_hand", "missing"), "cannot open");
  fails_with(with(kRunsLink, R"("offset":16)", R"("offset":15)"), "ends before");
  fails_with(with(kRunsLink, R"("offset":16)", R"("offset":41)"), "ends before");
  fails_with(with(kRunsLink, R"("offset":16)", R"("offset":18446744073709551615)"), "ends before");
  fails_with(with(kRunsLink, "[4,4]", "[4,5]"), "fewer cells");
  fails_with(with(kRunsLink, "[4,4]", "[4,3]"), "more cells");
  broken(0, 'g', "not a file of grids");
  broken(4, 2, "newer");
  broken(16, 8, "other cells");
  put("by_hand.grid", good.substr(0, good.size() - 1));
  fails_with(kRunsLink, "cut off");
  put("by_hand.grid", "GRID");
  fails_with(kRunsLink, "not a file of grids");
}

TEST_F(GridBlob, AFileIsNamedAfterTheJsonAndItsContents)
{
  BlobName name;
  ASSERT_TRUE(name_for("some/where/forest.json", 0x9f3c21aaU, name).ok);
  EXPECT_EQ(name.view(), "forest.9f3c21aa.grid");
  ASSERT_TRUE(name_for("a.b.json", 1, name).ok);
  EXPECT_EQ(name.view(), "a.b.00000001.grid");
  ASSERT_TRUE(name_for("in \"quotes\"\\for\xC3\xAAt.json", 1, name).ok);
  EXPECT_EQ(name.view(), "in _quotes__for__t.00000001.grid");
  EXPECT_FALSE(name_for(std::string(250, 'x') + ".json", 1, name).ok);
}

TEST_F(GridBlob, OnlyWhatNothingLinksToIsRemoved)
{
  const std::string before = "cave.00000001.grid";
  const std::string copied = "cave.00000002.grid";
  const std::string now = "cave.00000003.grid";
  const std::string others[] = {
    "cave.0000000A.grid",
    "cave.0000001.grid",
    "cave.00000001.grid.bak",
    "cave.grid",
    "cave.b.00000001.grid",
    "caves.00000001.grid",
    "forest.00000001.grid",
    "by_hand.grid"};
  for (const auto& name : {before, copied, now})
  {
    put(name, "cells");
  }
  for (const auto& name : others)
  {
    put(name, "cells");
  }
  put("cave.json", "{\"blob\": \"" + now + "\"}");
  // Named across the end of a block of what is read, and well into the file
  put(
    "cave copy.json.bak", std::string(3 * 4096 - 260, ' ') + "{\"blob\": \"" + copied + "\"}" + std::string(9999, ' '));
  remove_unlinked(at("cave.json").c_str(), now);
  EXPECT_FALSE(file::exists(at(before).c_str()));
  EXPECT_TRUE(file::exists(at(copied).c_str()));
  EXPECT_TRUE(file::exists(at(now).c_str()));
  for (const auto& name : others)
  {
    EXPECT_TRUE(file::exists(at(name).c_str())) << name;
  }
  // Once the copy is gone as well
  std::filesystem::remove(at("cave copy.json.bak"));
  remove_unlinked(at("cave.json").c_str(), now);
  EXPECT_FALSE(file::exists(at(copied).c_str()));
  EXPECT_TRUE(file::exists(at(now).c_str()));
}
