/**
 * @copyright 2026-present Brian Cairl
 *
 * @file text.hpp
 */
#pragma once

// C++ Standard Library
#include <concepts>
#include <ostream>
#include <string_view>

namespace lvl
{

/**
 * @brief A string kept somewhere else: a pointer to it, eight bytes whatever it says
 *
 * For values that are nearly always the same few ones over and over -- the type, animations and label
 * of ten thousand trees -- where a <code>FixedString</code> in each would be ten thousand copies of the
 * widest it may ever be.
 *
 * What it points at is NUL-terminated and must outlive it, so there are two ways to make one and no
 * way to do it by accident: from a string literal, and with <code>stored()</code> by whoever owns the
 * storage (<code>project::intern_text</code>, for a project). Anything else is a compile error.
 */
class Text
{
public:
  constexpr Text() = default;

  consteval Text(const char* literal) : data_{literal} {}  // NOLINT: implicit by design

  /// Wraps text in storage that outlives it; <code>s</code> is NUL-terminated
  [[nodiscard]] static constexpr Text stored(const char* s)
  {
    Text out;
    out.data_ = s;
    return out;
  }

  constexpr void clear() { data_ = ""; }

  [[nodiscard]] constexpr const char* c_str() const { return data_; }
  [[nodiscard]] constexpr std::string_view view() const { return std::string_view{data_}; }
  [[nodiscard]] constexpr bool empty() const { return data_[0] == '\0'; }
  [[nodiscard]] constexpr std::size_t size() const { return view().size(); }
  constexpr operator std::string_view() const { return view(); }  // NOLINT: implicit by design

  /// Two that share storage are equal without reading either, which is the ordinary case
  friend constexpr bool operator==(const Text& lhs, const Text& rhs)
  {
    return lhs.data_ == rhs.data_ or lhs.view() == rhs.view();
  }
  template <typename T>
    requires(!std::same_as<T, Text> and std::convertible_to<const T&, std::string_view>)
  friend constexpr bool operator==(const Text& lhs, const T& rhs)
  {
    return lhs.view() == static_cast<std::string_view>(rhs);
  }

  friend std::ostream& operator<<(std::ostream& os, const Text& text) { return os << text.data_; }

private:
  const char* data_ = "";
};

}  // namespace lvl
