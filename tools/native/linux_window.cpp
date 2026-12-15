#include "linux_window.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <thread>

#include <poll.h>
#include <unistd.h>

#ifdef RTXWSI_HAVE_WAYLAND
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "wsi/xdg-shell-client-protocol.h"
#endif

#ifdef RTXWSI_HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#endif

namespace rtxwsi {

#ifdef RTXWSI_HAVE_WAYLAND
class WaylandWindow final : public LinuxWindow {
public:
  ~WaylandWindow() override {
    destroy();
  }

  bool initialize(const CreateOptions& options, std::string* error) {
    m_width = std::max(options.width, 1u);
    m_height = std::max(options.height, 1u);
    m_fullscreen = options.fullscreen;
    m_backendName = "wayland";

    m_display = wl_display_connect(nullptr);
    if (!m_display) {
      if (error) *error = "wl_display_connect() failed";
      return false;
    }

    m_registry = wl_display_get_registry(m_display);
    static const wl_registry_listener registryListener = {
      &WaylandWindow::onRegistryGlobal,
      &WaylandWindow::onRegistryGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &registryListener, this);

    if (wl_display_roundtrip(m_display) < 0) {
      if (error) *error = "Wayland roundtrip (registry) failed";
      return false;
    }
    if (!m_compositor || !m_wmBase) {
      if (error) *error = "Wayland compositor or xdg_wm_base unavailable";
      return false;
    }

    m_surface = wl_compositor_create_surface(m_compositor);
    if (!m_surface) {
      if (error) *error = "wl_compositor_create_surface() failed";
      return false;
    }
    m_xdgSurface = xdg_wm_base_get_xdg_surface(m_wmBase, m_surface);
    if (!m_xdgSurface) {
      if (error) *error = "xdg_wm_base_get_xdg_surface() failed";
      return false;
    }
    static const xdg_surface_listener xdgSurfaceListener = { &WaylandWindow::onXdgSurfaceConfigure };
    xdg_surface_add_listener(m_xdgSurface, &xdgSurfaceListener, this);

    m_toplevel = xdg_surface_get_toplevel(m_xdgSurface);
    if (!m_toplevel) {
      if (error) *error = "xdg_surface_get_toplevel() failed";
      return false;
    }
    static const xdg_toplevel_listener toplevelListener = {
      &WaylandWindow::onToplevelConfigure,
      &WaylandWindow::onToplevelClose,
      &WaylandWindow::onToplevelConfigureBounds,
      &WaylandWindow::onToplevelWmCapabilities,
    };
    xdg_toplevel_add_listener(m_toplevel, &toplevelListener, this);

    xdg_toplevel_set_title(m_toplevel, options.title.c_str());
    xdg_toplevel_set_app_id(m_toplevel, "rtx-remix-linux");
    if (m_fullscreen) {
      xdg_toplevel_set_fullscreen(m_toplevel, nullptr);
    }

    wl_surface_commit(m_surface);

    // Odbierz pierwszy configure (takze ewentualne capabilities klawiatury).
    for (int i = 0; i < 4 && !m_configured; ++i) {
      if (wl_display_roundtrip(m_display) < 0) {
        if (error) *error = "Wayland roundtrip (xdg configure) failed";
        return false;
      }
    }
    if (!m_configured) {
      // Niektore kompozytory wysylaja configure dopiero po kolejnym commicie.
      wl_surface_commit(m_surface);
      wl_display_roundtrip(m_display);
    }
    if (m_seat && !m_keyboard) {
      // Drugi roundtrip na wypadek, gdyby seat capabilities przyszly po configure.
      wl_display_roundtrip(m_display);
    }
    m_resized = false;
    return true;
  }

  void pollEvents(bool wait) override {
    if (!m_display) return;

    while (wl_display_prepare_read(m_display) != 0) {
      wl_display_dispatch_pending(m_display);
    }
    wl_display_flush(m_display);

    pollfd pfd = { wl_display_get_fd(m_display), POLLIN, 0 };
    const int timeout = wait ? -1 : 0;
    const int result = ::poll(&pfd, 1, timeout);
    if (result > 0 && (pfd.revents & POLLIN)) {
      if (wl_display_read_events(m_display) < 0) {
        m_shouldClose = true;
      }
    } else {
      wl_display_cancel_read(m_display);
    }
    wl_display_dispatch_pending(m_display);
  }

  void setFullscreen(bool fullscreen) override {
    if (!m_toplevel || m_fullscreen == fullscreen) return;
    m_fullscreen = fullscreen;
    if (fullscreen) {
      xdg_toplevel_set_fullscreen(m_toplevel, nullptr);
    } else {
      xdg_toplevel_unset_fullscreen(m_toplevel);
    }
    wl_surface_commit(m_surface);
  }

  void toggleFullscreen() override {
    setFullscreen(!m_fullscreen);
  }

  dxvk::linux_wsi::WindowHandle windowHandle() const override {
    dxvk::linux_wsi::WindowHandle handle;
    handle.platform = dxvk::linux_wsi::Platform::Wayland;
    handle.display = m_display;
    handle.waylandSurface = m_surface;
    return handle;
  }

private:
  void destroy() {
    if (m_keyboard) {
      wl_keyboard_destroy(m_keyboard);
      m_keyboard = nullptr;
    }
    if (m_keyboardKeymap) {
      xkb_keymap_unref(m_keyboardKeymap);
      m_keyboardKeymap = nullptr;
    }
    if (m_xkbState) {
      xkb_state_unref(m_xkbState);
      m_xkbState = nullptr;
    }
    if (m_xkbContext) {
      xkb_context_unref(m_xkbContext);
      m_xkbContext = nullptr;
    }
    if (m_toplevel) {
      xdg_toplevel_destroy(m_toplevel);
      m_toplevel = nullptr;
    }
    if (m_xdgSurface) {
      xdg_surface_destroy(m_xdgSurface);
      m_xdgSurface = nullptr;
    }
    if (m_surface) {
      wl_surface_destroy(m_surface);
      m_surface = nullptr;
    }
    if (m_seat) {
      wl_seat_destroy(m_seat);
      m_seat = nullptr;
    }
    if (m_wmBase) {
      xdg_wm_base_destroy(m_wmBase);
      m_wmBase = nullptr;
    }
    if (m_compositor) {
      wl_compositor_destroy(m_compositor);
      m_compositor = nullptr;
    }
    if (m_registry) {
      wl_registry_destroy(m_registry);
      m_registry = nullptr;
    }
    if (m_display) {
      wl_display_disconnect(m_display);
      m_display = nullptr;
    }
  }

  static void onRegistryGlobal(void* data, wl_registry* registry, uint32_t name,
                               const char* interface, uint32_t version) {
    auto* self = static_cast<WaylandWindow*>(data);
    if (std::strcmp(interface, wl_compositor_interface.name) == 0) {
      const uint32_t bindVersion = std::min(version, 4u);
      self->m_compositor = static_cast<wl_compositor*>(wl_registry_bind(
        registry, name, &wl_compositor_interface, bindVersion));
    } else if (std::strcmp(interface, xdg_wm_base_interface.name) == 0) {
      const uint32_t bindVersion = std::min(version, 2u);
      self->m_wmBase = static_cast<xdg_wm_base*>(wl_registry_bind(
        registry, name, &xdg_wm_base_interface, bindVersion));
      static const xdg_wm_base_listener wmBaseListener = { &WaylandWindow::onWmBasePing };
      xdg_wm_base_add_listener(self->m_wmBase, &wmBaseListener, self);
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
      const uint32_t bindVersion = std::min(version, 5u);
      self->m_seat = static_cast<wl_seat*>(wl_registry_bind(
        registry, name, &wl_seat_interface, bindVersion));
      static const wl_seat_listener seatListener = {
        &WaylandWindow::onSeatCapabilities,
        &WaylandWindow::onSeatName,
      };
      wl_seat_add_listener(self->m_seat, &seatListener, self);
    }
  }

  static void onRegistryGlobalRemove(void*, wl_registry*, uint32_t) {}

  static void onWmBasePing(void* data, xdg_wm_base* wmBase, uint32_t serial) {
    (void) data;
    xdg_wm_base_pong(wmBase, serial);
  }

  static void onXdgSurfaceConfigure(void* data, xdg_surface* surface, uint32_t serial) {
    auto* self = static_cast<WaylandWindow*>(data);
    xdg_surface_ack_configure(surface, serial);
    self->m_configured = true;
  }

  static void onToplevelConfigure(void* data, xdg_toplevel*, int32_t width, int32_t height,
                                  wl_array* states) {
    auto* self = static_cast<WaylandWindow*>(data);
    bool fullscreen = false;
    if (states) {
      for (uint32_t* state = static_cast<uint32_t*>(states->data);
           reinterpret_cast<uint8_t*>(state) < reinterpret_cast<uint8_t*>(states->data) + states->size;
           ++state) {
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) {
          fullscreen = true;
        }
      }
    }
    self->m_fullscreen = fullscreen;
    if (width > 0 && height > 0 &&
        (static_cast<uint32_t>(width) != self->m_width || static_cast<uint32_t>(height) != self->m_height)) {
      self->m_width = static_cast<uint32_t>(width);
      self->m_height = static_cast<uint32_t>(height);
      self->m_resized = true;
    }
  }

  static void onToplevelClose(void* data, xdg_toplevel*) {
    static_cast<WaylandWindow*>(data)->m_shouldClose = true;
  }

  static void onToplevelConfigureBounds(void*, xdg_toplevel*, int32_t, int32_t) {}

  static void onToplevelWmCapabilities(void*, xdg_toplevel*, wl_array*) {}

  static void onSeatCapabilities(void* data, wl_seat* seat, uint32_t capabilities) {
    auto* self = static_cast<WaylandWindow*>(data);
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0) {
      if (!self->m_keyboard) {
        self->m_keyboard = wl_seat_get_keyboard(seat);
        static const wl_keyboard_listener keyboardListener = {
          &WaylandWindow::onKeyboardKeymap,
          &WaylandWindow::onKeyboardEnter,
          &WaylandWindow::onKeyboardLeave,
          &WaylandWindow::onKeyboardKey,
          &WaylandWindow::onKeyboardModifiers,
          &WaylandWindow::onKeyboardRepeatInfo,
        };
        wl_keyboard_add_listener(self->m_keyboard, &keyboardListener, self);
      }
    } else if (self->m_keyboard) {
      wl_keyboard_destroy(self->m_keyboard);
      self->m_keyboard = nullptr;
    }
  }

  static void onSeatName(void*, wl_seat*, const char*) {}

  void setKeymap(int fd, uint32_t size) {
    if (fd < 0) return;
    std::string map(size, '\0');
    size_t offset = 0;
    while (offset < size) {
      const ssize_t n = ::read(fd, map.data() + offset, size - offset);
      if (n <= 0) break;
      offset += static_cast<size_t>(n);
    }
    ::close(fd);
    if (offset != size) return;

    if (!m_xkbContext) {
      m_xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    }
    if (!m_xkbContext) return;
    if (m_keyboardKeymap) {
      xkb_keymap_unref(m_keyboardKeymap);
      m_keyboardKeymap = nullptr;
    }
    if (m_xkbState) {
      xkb_state_unref(m_xkbState);
      m_xkbState = nullptr;
    }
    m_keyboardKeymap = xkb_keymap_new_from_string(
      m_xkbContext, map.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (m_keyboardKeymap) {
      m_xkbState = xkb_state_new(m_keyboardKeymap);
    }
  }

  static void onKeyboardKeymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
      static_cast<WaylandWindow*>(data)->setKeymap(fd, size);
    } else if (fd >= 0) {
      ::close(fd);
    }
  }

  static void onKeyboardEnter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
  static void onKeyboardLeave(void*, wl_keyboard*, uint32_t, wl_surface*) {}

  static void onKeyboardKey(void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t key, uint32_t state) {
    auto* self = static_cast<WaylandWindow*>(data);
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
    const xkb_keysym_t sym = self->m_xkbState
      ? xkb_state_key_get_one_sym(self->m_xkbState, key + 8)
      : XKB_KEY_NoSymbol;
    if (sym == XKB_KEY_Escape) {
      self->m_shouldClose = true;
    } else if (sym == XKB_KEY_F11) {
      self->toggleFullscreen();
    }
  }

  static void onKeyboardModifiers(void* data, wl_keyboard*, uint32_t serial, uint32_t depressed,
                                  uint32_t latched, uint32_t locked, uint32_t group) {
    (void) serial; (void) depressed; (void) latched; (void) locked; (void) group;
    auto* self = static_cast<WaylandWindow*>(data);
    (void) self;
  }

  static void onKeyboardRepeatInfo(void*, wl_keyboard*, int32_t, int32_t) {}

  wl_display* m_display = nullptr;
  wl_registry* m_registry = nullptr;
  wl_compositor* m_compositor = nullptr;
  xdg_wm_base* m_wmBase = nullptr;
  wl_seat* m_seat = nullptr;
  wl_surface* m_surface = nullptr;
  xdg_surface* m_xdgSurface = nullptr;
  xdg_toplevel* m_toplevel = nullptr;
  wl_keyboard* m_keyboard = nullptr;
  xkb_context* m_xkbContext = nullptr;
  xkb_keymap* m_keyboardKeymap = nullptr;
  xkb_state* m_xkbState = nullptr;
  bool m_configured = false;
};
#endif // RTXWSI_HAVE_WAYLAND

#ifdef RTXWSI_HAVE_X11
class X11Window final : public LinuxWindow {
public:
  ~X11Window() override {
    destroy();
  }

  bool initialize(const CreateOptions& options, std::string* error) {
    m_width = std::max(options.width, 1u);
    m_height = std::max(options.height, 1u);
    m_fullscreen = options.fullscreen;
    m_backendName = "x11";

    m_display = XOpenDisplay(nullptr);
    if (!m_display) {
      if (error) *error = "XOpenDisplay() failed";
      return false;
    }
    const int screen = DefaultScreen(m_display);
    const Window root = RootWindow(m_display, screen);

    XSetWindowAttributes attrs = {};
    attrs.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | FocusChangeMask;
    attrs.background_pixel = BlackPixel(m_display, screen);
    m_window = XCreateWindow(m_display, root, 0, 0, m_width, m_height, 0,
                             CopyFromParent, InputOutput, CopyFromParent,
                             CWEventMask | CWBackPixel, &attrs);
    if (m_window == 0) {
      if (error) *error = "XCreateWindow() failed";
      return false;
    }

    XStoreName(m_display, m_window, options.title.c_str());
    XWMHints* hints = XAllocWMHints();
    if (hints) {
      hints->flags = InputHint | StateHint;
      hints->input = True;
      hints->initial_state = NormalState;
      XSetWMHints(m_display, m_window, hints);
      XFree(hints);
    }

    m_wmDelete = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(m_display, m_window, &m_wmDelete, 1);
    m_netWmState = XInternAtom(m_display, "_NET_WM_STATE", False);
    m_netWmStateFullscreen = XInternAtom(m_display, "_NET_WM_STATE_FULLSCREEN", False);

    XMapWindow(m_display, m_window);
    XFlush(m_display);
    if (m_fullscreen) {
      setFullscreen(true);
    }
    // Pobierz biezacy rozmiar po mapowaniu.
    XWindowAttributes actual = {};
    if (XGetWindowAttributes(m_display, m_window, &actual) && actual.width > 0 && actual.height > 0) {
      m_width = static_cast<uint32_t>(actual.width);
      m_height = static_cast<uint32_t>(actual.height);
    }
    m_resized = false;
    return true;
  }

  void pollEvents(bool wait) override {
    if (!m_display) return;
    while (XPending(m_display) > 0) {
      XEvent event = {};
      XNextEvent(m_display, &event);
      if (event.type == ClientMessage &&
          static_cast<Atom>(event.xclient.data.l[0]) == m_wmDelete) {
        m_shouldClose = true;
      } else if (event.type == ConfigureNotify) {
        const uint32_t w = static_cast<uint32_t>(event.xconfigure.width);
        const uint32_t h = static_cast<uint32_t>(event.xconfigure.height);
        if (w > 0 && h > 0 && (w != m_width || h != m_height)) {
          m_width = w;
          m_height = h;
          m_resized = true;
        }
      } else if (event.type == KeyPress) {
        const KeySym sym = XLookupKeysym(&event.xkey, 0);
        const bool alt = (event.xkey.state & Mod1Mask) != 0;
        if (sym == XK_Escape) {
          m_shouldClose = true;
        } else if (sym == XK_F11 || (alt && sym == XK_Return)) {
          toggleFullscreen();
        }
      } else if (event.type == DestroyNotify) {
        m_shouldClose = true;
      }
    }
    XFlush(m_display);
    if (wait) {
      // Krotkie oczekiwanie na zdarzenie (uzywane tylko w trybie interaktywnym).
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
  }

  void setFullscreen(bool fullscreen) override {
    if (!m_display || !m_window || m_fullscreen == fullscreen) return;
    m_fullscreen = fullscreen;
    XEvent event = {};
    event.type = ClientMessage;
    event.xclient.window = m_window;
    event.xclient.message_type = m_netWmState;
    event.xclient.format = 32;
    event.xclient.data.l[0] = fullscreen ? 1 : 0;
    event.xclient.data.l[1] = static_cast<long>(m_netWmStateFullscreen);
    event.xclient.data.l[2] = 0;
    event.xclient.data.l[3] = 1;
    XSendEvent(m_display, DefaultRootWindow(m_display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &event);
    XFlush(m_display);
  }

  void toggleFullscreen() override {
    setFullscreen(!m_fullscreen);
  }

  dxvk::linux_wsi::WindowHandle windowHandle() const override {
    dxvk::linux_wsi::WindowHandle handle;
    handle.platform = dxvk::linux_wsi::Platform::X11;
    handle.display = m_display;
    handle.x11Window = static_cast<unsigned long>(m_window);
    return handle;
  }

private:
  void destroy() {
    if (m_display && m_window) {
      XDestroyWindow(m_display, m_window);
      m_window = 0;
    }
    if (m_display) {
      XCloseDisplay(m_display);
      m_display = nullptr;
    }
  }

  Display* m_display = nullptr;
  Window m_window = 0;
  Atom m_wmDelete = 0;
  Atom m_netWmState = 0;
  Atom m_netWmStateFullscreen = 0;
};
#endif // RTXWSI_HAVE_X11

LinuxWindow::~LinuxWindow() = default;

std::unique_ptr<LinuxWindow> LinuxWindow::create(const CreateOptions& options, std::string* error) {
  std::string errors;

  auto tryWayland = [&]() -> std::unique_ptr<LinuxWindow> {
#ifdef RTXWSI_HAVE_WAYLAND
    if (options.backend == Backend::X11) return nullptr;
    if (options.backend == Backend::Auto &&
        (std::getenv("WAYLAND_DISPLAY") == nullptr || std::getenv("WAYLAND_DISPLAY")[0] == '\0')) {
      errors += "Wayland: WAYLAND_DISPLAY nie jest ustawione; ";
      return nullptr;
    }
    std::string waylandError;
    auto window = std::make_unique<WaylandWindow>();
    if (window->initialize(options, &waylandError)) {
      return window;
    }
    errors += "Wayland: " + waylandError + "; ";
#else
    errors += "Wayland: zbudowano bez wsparcia Wayland; ";
#endif
    return nullptr;
  };

  auto tryX11 = [&]() -> std::unique_ptr<LinuxWindow> {
#ifdef RTXWSI_HAVE_X11
    if (options.backend == Backend::Wayland) return nullptr;
    if (options.backend == Backend::Auto &&
        (std::getenv("DISPLAY") == nullptr || std::getenv("DISPLAY")[0] == '\0')) {
      errors += "X11: DISPLAY nie jest ustawione; ";
      return nullptr;
    }
    std::string x11Error;
    auto window = std::make_unique<X11Window>();
    if (window->initialize(options, &x11Error)) {
      return window;
    }
    errors += "X11: " + x11Error + "; ";
#else
    errors += "X11: zbudowano bez wsparcia X11; ";
#endif
    return nullptr;
  };

  if (auto window = tryWayland()) {
    return window;
  }
  if (auto window = tryX11()) {
    return window;
  }

  if (error) *error = errors.empty() ? "brak dostepnego backendu okien" : errors;
  return nullptr;
}

} // namespace rtxwsi
