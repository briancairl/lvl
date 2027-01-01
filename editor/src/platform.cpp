/**
 * @copyright 2026-present Brian Cairl
 *
 * @file platform.cpp
 */

// C++ Standard Library
#include <algorithm>
#include <array>
#include <cfloat>
#include <utility>

// Dear ImGui
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

// OpenGL
#if defined(__EMSCRIPTEN__)
#include <GLES3/gl3.h>
#else
#include <imgui_impl_opengl3_loader.h>
#endif  // defined(__EMSCRIPTEN__)

// Enums the imgui GL loader doesn't declare (values from the OpenGL spec)
#ifndef GL_NEAREST
#define GL_NEAREST 0x2600
#endif
#ifndef GL_PACK_ALIGNMENT
#define GL_PACK_ALIGNMENT 0x0D05
#endif
#ifndef GL_UNPACK_ALIGNMENT
#define GL_UNPACK_ALIGNMENT 0x0CF5
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE_WRAP_S
#define GL_TEXTURE_WRAP_S 0x2802
#endif
#ifndef GL_TEXTURE_WRAP_T
#define GL_TEXTURE_WRAP_T 0x2803
#endif

// GLFW
#include <GLFW/glfw3.h>

// LVL
#include "icon.hpp"
#include "lvl/core/logging.hpp"
#include "lvl/editor/platform.hpp"

namespace lvl::editor
{
namespace
{

GLFWwindow* window = nullptr;
/// Where the mouse was last seen in the window, and whether it is being said to be there still (begin_frame)
ImVec2 last_mouse{0.0F, 0.0F};
bool mouse_is_kept = false;

void on_glfw_error(int error, const char* description)
{
  LVL_LOG_ERROR() << "GLFW error " << error << ": " << description;
}

#if !defined(__EMSCRIPTEN__)
/// The window manager picks the size nearest to what it draws, and GLFW copies the pixels
void set_icon()
{
  // GLFW takes them as mutable, and only reads them
  static auto small = icon::rasterize<1>(icon::kSmall);
  static auto large = icon::rasterize<1>(icon::kLarge);
  static auto doubled = icon::rasterize<2>(icon::kLarge);
  static auto huge = icon::rasterize<4>(icon::kLarge);
  const std::array<GLFWimage, 4> images{
    GLFWimage{16, 16, small.data()},
    GLFWimage{32, 32, large.data()},
    GLFWimage{64, 64, doubled.data()},
    GLFWimage{128, 128, huge.data()},
  };
  glfwSetWindowIcon(window, static_cast<int>(images.size()), images.data());
}
#endif  // !defined(__EMSCRIPTEN__)

}  // namespace

Status initialize(const PlatformConfig& config)
{
  glfwSetErrorCallback(on_glfw_error);
  if (glfwInit() == GLFW_FALSE)
  {
    return Status::error("failed to initialize GLFW (is a display available?)");
  }
#if defined(__EMSCRIPTEN__)
  const char* glsl_version = "#version 300 es";
  glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#else
  const char* glsl_version = "#version 330";
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#endif  // defined(__EMSCRIPTEN__)
  if (config.hidden)
  {
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
  }
  window = glfwCreateWindow(config.width, config.height, config.title, nullptr, nullptr);
  if (window == nullptr)
  {
    glfwTerminate();
    return Status::error("failed to create a window with an OpenGL 3.3 / WebGL2 context");
  }
  glfwMakeContextCurrent(window);
#if !defined(__EMSCRIPTEN__)
  // The browser paces frames itself (requestAnimationFrame), and has the page's icon
  glfwSwapInterval(1);
  set_icon();
#endif  // !defined(__EMSCRIPTEN__)

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  // The style profile is applied by the editor (see lvl/editor/style.hpp)
  ImGui::StyleColorsDark();

  ImGui_ImplGlfw_InitForOpenGL(window, true);
#if defined(__EMSCRIPTEN__)
  ImGui_ImplGlfw_InstallEmscriptenCallbacks(window, "#canvas");
#endif  // defined(__EMSCRIPTEN__)
  // The layout is read and written by the editor, in the user's config (see layout.cpp), not by
  // ImGui into whatever folder the editor was started from
  io.IniFilename = nullptr;
  ImGui_ImplOpenGL3_Init(glsl_version);
  LVL_LOG_INFO() << "Platform initialized (ImGui " << ImGui::GetVersion() << ")";
  return Status::okay();
}

void shutdown()
{
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  glfwDestroyWindow(window);
  glfwTerminate();
  window = nullptr;
}

bool should_close() { return glfwWindowShouldClose(window) != 0; }

void request_close() { glfwSetWindowShouldClose(window, GLFW_TRUE); }

void cancel_close() { glfwSetWindowShouldClose(window, GLFW_FALSE); }

void begin_frame()
{
  glfwPollEvents();
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplGlfw_NewFrame();

  // A mouse that has left the window is at -FLT_MAX as far as ImGui goes, and whatever was being dragged
  // would go there with it. While a button is held it stays where it was last seen instead
  ImGuiIO& io = ImGui::GetIO();
  if (std::exchange(mouse_is_kept, false))
  {
    io.MousePos = ImVec2{-FLT_MAX, -FLT_MAX};
  }
  ImGui::NewFrame();
  if (ImGui::IsMousePosValid(&io.MousePos))
  {
    last_mouse = io.MousePos;
    return;
  }
  for (int button = 0; button < ImGuiMouseButton_COUNT; ++button)
  {
    mouse_is_kept = mouse_is_kept or ImGui::IsMouseDown(button) or ImGui::IsMouseReleased(button);
  }
  if (mouse_is_kept)
  {
    io.MousePos = last_mouse;
  }
}

void end_frame()
{
  ImGui::Render();
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  glViewport(0, 0, width, height);
  glClearColor(0.10F, 0.10F, 0.11F, 1.0F);
  glClear(GL_COLOR_BUFFER_BIT);
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
  glfwSwapBuffers(window);
}

void upload(Texture& texture, const image::Image& img, bool smooth)
{
  if (img.empty())
  {
    release(texture);
    return;
  }
  if (texture.id == 0)
  {
    GLuint id = 0;
    glGenTextures(1, &id);
    texture.id = id;
  }
  glBindTexture(GL_TEXTURE_2D, texture.id);
  const GLint filter = smooth ? GL_LINEAR : GL_NEAREST;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.pixels);
  texture.width = img.width;
  texture.height = img.height;
}

void release(Texture& texture)
{
  if (texture.id != 0)
  {
    const GLuint id = texture.id;
    glDeleteTextures(1, &id);
  }
  texture = Texture{};
}

void read_framebuffer(memory::Arena& arena, image::Image& out)
{
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  out = image::create(arena, std::max(width, 1), std::max(height, 1));
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, out.width, out.height, GL_RGBA, GL_UNSIGNED_BYTE, out.pixels);
  // GL rows are bottom-up
  for (int y = 0; y < out.height / 2; ++y)
  {
    for (int x = 0; x < out.width; ++x)
    {
      std::swap(out.at(x, y), out.at(x, out.height - 1 - y));
    }
  }
}

void set_title(const char* title) { glfwSetWindowTitle(window, title); }

}  // namespace lvl::editor
