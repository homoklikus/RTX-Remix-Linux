#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "vulkan/vulkan_window_linux.h"

namespace rtxwsi {

  // Natywne okno Linuksa dla demonstracji WSI: Wayland (xdg-shell) lub X11.
  class LinuxWindow {
  public:
    enum class Backend {
      Auto,
      Wayland,
      X11,
    };

    struct CreateOptions {
      uint32_t width = 1280;
      uint32_t height = 720;
      std::string title = "RTX Remix Linux";
      Backend backend = Backend::Auto;
      bool fullscreen = false;
    };

    static std::unique_ptr<LinuxWindow> create(const CreateOptions& options, std::string* error);
    virtual ~LinuxWindow();

    LinuxWindow(const LinuxWindow&) = delete;
    LinuxWindow& operator=(const LinuxWindow&) = delete;

    // Przetwarza zdarzenia okna bez blokowania (lub z blokowaniem, gdy wait=true).
    virtual void pollEvents(bool wait = false) = 0;
    virtual void setFullscreen(bool fullscreen) = 0;
    virtual void toggleFullscreen() = 0;

    virtual dxvk::linux_wsi::WindowHandle windowHandle() const = 0;

    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }
    bool shouldClose() const { return m_shouldClose; }
    bool fullscreen() const { return m_fullscreen; }
    bool consumeResized() {
      const bool r = m_resized;
      m_resized = false;
      return r;
    }
    const char* backendName() const { return m_backendName; }

  protected:
    LinuxWindow() = default;

    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool m_shouldClose = false;
    bool m_fullscreen = false;
    bool m_resized = false;
    const char* m_backendName = "unknown";
  };

} // namespace rtxwsi
