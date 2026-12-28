// MIT License © 2025 Binary Dice Games
/**
 * @file server.hpp
 * @brief wish::server — RMI server with wish session lifecycle management.
 */
#pragma once

#include <context/context.hpp>
#include <context/logger.hpp>
#include <context/persistent_store.hpp>
#include <server/renderer.hpp>
#include <context/frame_pacer.hpp>
#include "src/rmi/server/server.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>

namespace bdg::wish {

/**
 * @brief True if @p host is a loopback bind address: `localhost`,
 *        `127.x.x.x`, `::1` or `[::1]`. A server bound to one only accepts
 *        local connections (see `server::set_persistent_sandboxes()`).
 */
bool is_loopback_host(const std::string& host);

/**
 * @brief Hosts wish UI elements over an RMI transport.
 *
 * Inherits all RMI server behaviour from `bison::rmi::server` and adds:
 * - Automatic wish class registration on `start()`.
 * - Per-client `wish::context` lifecycle (created/destroyed with the
 *   connection), stored directly in the base class's `session_contexts()`.
 * - A renderer-driven frame loop that calls `begin_frame` / `render_node` /
 *   `end_frame` on every connected session at a fixed rate.
 *
 * ## Usage
 *
 * Subclass and override the wish-level hooks:
 * ```cpp
 * class my_server : public wish::server {
 *  protected:
 *   void on_session_created(wish::context& s) override { ... }
 *   void on_session_destroyed(wish::context& s) override { ... }
 * };
 * ```
 *
 * @note Call `stop()` before the server is destroyed so that virtual overrides
 *       of the lifecycle callbacks fire correctly on disconnect.
 */
class server : public bison::rmi::server {
 public:
  /**
   * @brief Construct a wish server that borrows an externally-owned transport.
   * @param transport  Transport owned by the caller; must outlive the server.
   * @param r          Renderer used by the frame loop.
   * @param serializer How RMI messages are represented; must match the clients'.
   */
  explicit server(
      bison::rmi::transport::server_transport_iface& transport,
      std::unique_ptr<renderer> r,
      bison::rmi::shared::serializer_ptr serializer = bison::rmi::shared::default_serializer());

  ~server();

  server(const server&) = delete;
  server& operator=(const server&) = delete;
  server(server&&) = delete;
  server& operator=(server&&) = delete;

  /**
   * @brief Register wish classes, start the render loop, then begin accepting
   *        client connections.
   *
   * @param auth_module   Optional authentication hook (see
   *                     `bison::rmi::auth_module_iface`), evaluated once per
   *                     connection. `nullptr` (default) disables the
   *                     feature: every session is anonymous (no user store,
   *                     temp sandbox), regardless of
   *                     `set_persistent_sandboxes()`.
   *                     A parameter rather than a setter, since the module
   *                     cannot sensibly change once the accept loop is
   *                     running -- mirrors `bison::rmi::server::listen()`.
   * @param listen_params Forwarded unchanged to the underlying transport's
   *                     `start()` (via `bison::rmi::server::listen()`) --
   *                     e.g. `cert_file`/`key_file`/`ca_file`/etc. for a
   *                     `tls_socket_server_transport` (see
   *                     `docs/tls.md` in bison). Empty (default) for
   *                     transports that need no extra parameters.
   * @throws std::runtime_error (from the transport) if listening fails, e.g.
   *         the port is already in use. The render loop started beforehand
   *         is stopped again first, so the server is left stopped.
   */
  void start(bison::rmi::auth_module_ptr auth_module = nullptr, bison::dynamic listen_params = bison::dynamic{});

  /**
   * @brief Choose whether `start()` runs the render loop on its own thread
   *        (the default) or leaves it to the host, which then calls
   *        `run_frame()` itself.
   *
   * The external mode exists for hosts whose rendering must happen on a
   * thread they own and that cannot block in a loop -- e.g. the browser
   * (Emscripten) build, where WebGL only works on the browser main thread
   * and that thread must return to the browser after every frame. Call it
   * before `start()`; changing it afterwards has no effect.
   *
   * @param external `true` to drive frames with `run_frame()`.
   */
  void set_external_render_loop(bool external) noexcept {
    external_render_loop_ = external;
  }

  /// @brief Caps the render rate (default 60 fps): at most one frame per
  ///        1/@p fps slot of a fixed time grid (see frame_pacer). Values < 1
  ///        are clamped to 1. May be called at any time.
  void set_max_fps(int fps) noexcept {
    min_frame_interval_us_.store(1000000 / (fps < 1 ? 1 : fps), std::memory_order_relaxed);
  }

  /// @brief See set_external_render_loop().
  bool external_render_loop() const noexcept {
    return external_render_loop_;
  }

  /**
   * @brief Run one iteration of the render loop: poll renderer events,
   *        tick, and draw a frame if one is due.
   *
   * Only for `set_external_render_loop(true)` servers, after `start()`. The
   * first call runs `renderer::setup()`; once the server stops running (the
   * renderer asked to quit, or `stop()` was called), the next call runs
   * `renderer::teardown()` and returns `false`. Always call it from the same
   * thread -- the renderer's thread. Unlike the internal loop it never
   * sleeps; the host paces the calls (e.g. requestAnimationFrame).
   *
   * @return `true` while the server is still running.
   */
  bool run_frame();

  /**
   * @brief Attach a shared logger that all sessions will write through.
   *
   * The logger is set as the `logger_service` of every new session; all
   * sessions therefore share a single log file.  Pass `nullptr` to disable
   * client-side logging.
   * Must be called before `start()`.
   *
   * The logger's `log_level` also drives the underlying bison trace hooks:
   * RMI trace lines (see `on_print()`) are produced only at `info` or above,
   * and carry decoded call payloads (`args=...`, `set` values, response
   * bodies) only at `trace`.  Below `info` the trace string is never even
   * formatted.
   */
  void set_logger(logger_ptr logger) {
    logger_ = std::move(logger);
    const log_level lvl = logger_ ? logger_->level() : log_level::none;
    set_trace_lines(lvl >= log_level::info);
    set_trace_payloads(lvl >= log_level::trace);
  }

  /**
   * @brief Allow widgets to reference files by absolute path.
   *
   * By default, widget file paths (e.g. `TextEditor::file_path`,
   * `Image::src`) must be relative and are sandboxed inside the session's
   * `resource_dir`.  Call this with `true` only for same-process deployments
   * (memory_transport) where the server and client share the host filesystem.
   *
   * Must be called before `start()`.
   */
  void set_allow_absolute_paths(bool allow) {
    allow_absolute_paths_ = allow;
  }

  /**
   * @brief Allow widgets to fetch `http://`/`https://` resource URLs.
   *
   * By default, widget file paths that look like a URL (e.g. `Image::src`,
   * `Element.font_path`) are rejected outright -- no network request is ever
   * made, matching the fail-closed default of `set_allow_absolute_paths()`.
   * Call this with `true` to let `file_service::resolve_or_fetch()` download
   * such URLs into the session sandbox (still subject to its own
   * extension allowlist).
   *
   * Must be called before `start()`.
   */
  void set_allow_url_fetch(bool allow) {
    allow_url_fetch_ = allow;
  }

  /**
   * @brief Set the default UI theme preset applied to each newly-connected
   *        session's `style_service` before the client does anything.
   *
   * A client that never calls `style_service::preset` (or the CLI client's
   * equivalent `--theme`) keeps whatever this sets; a client that does call
   * it overrides this default for its own session only.
   *
   * Must be called before `start()`.
   *
   * @param name A registered theme name, e.g. `"dark"`, `"light"`,
   *             `"classic"`, or `"wish"` (the default) -- see
   *             `imgui_renderer::register_theme()`.
   */
  void set_default_theme(std::string name) {
    default_theme_ = std::move(name);
  }

  /**
   * @brief Set the UI language every new session starts with (e.g. `"es"`).
   *
   * Server-side forms load their `res/<module>/i18n/<lang>.lang` translation
   * files for this language until the client calls `set_language`. Empty
   * (the default) selects `en`. Must be called before `start()`.
   *
   * @param lang Language code: letters, digits, `-` and `_` only.
   * @throws std::invalid_argument for any other character.
   */
  void set_default_language(std::string lang);

  /**
   * @brief Whether identified sessions keep their sandbox across runs.
   *
   * When on, a session whose auth module yields a valid identity uses
   * `home().user_sandbox_dir(identity)` as its `resource_dir`, never
   * deleted by wish, instead of a throwaway temp directory. Anonymous
   * sessions always get the temp directory. See src/context/DESIGN.md.
   *
   * Unset, the default depends on the transport: off for a TCP or TLS
   * listener (reachable from the network, and `local_auth_module` trusts
   * the client-claimed identity), on for every other transport. A caller
   * that knows a TCP listener is bound to loopback (see
   * `is_loopback_host()`) turns it on explicitly.
   *
   * Must be called before `start()`.
   */
  void set_persistent_sandboxes(bool enable) {
    persistent_sandboxes_ = enable;
  }

  /// @brief See set_persistent_sandboxes(); the effective value.
  bool persistent_sandboxes() const noexcept {
    return persistent_sandboxes_.value_or(!network_transport_);
  }

  /**
   * @brief Identities allowed to change server-store settings (e.g. the
   *        saved default theme) through server-side settings tools such as
   *        the bdg/desktop/conf form; see `context::settings_admin`.
   *
   * Empty (the default): no session may. The identity comes from the auth
   * module, so with `local_auth_module` (which trusts the client's claimed
   * username) only list admins on trusted, local deployments. Names are
   * normalized (see `normalize_identity()`); invalid ones are dropped.
   *
   * Must be called before `start()`.
   */
  void set_settings_admins(const std::set<std::string>& identities);

  /**
   * @brief Set the root of the wish home (see `wish_home` and
   *        src/context/DESIGN.md): where the server store, user stores
   *        and persistent sandboxes live.
   *
   * Defaults to `wish_home::default_root()` (`$WISH_HOME`, else
   * `~/.wish`). Empty also selects the default. Files are created on first
   * use only.
   *
   * Must be called before `start()`.
   */
  void set_home(std::filesystem::path root) {
    stores_ = std::make_shared<store_registry>(wish_home{std::move(root)});
  }

  /// @brief The wish home this server uses.
  const wish_home& home() const noexcept {
    return stores_->home();
  }

  /**
   * @brief The server store, shared by every session of this server and
   *        reachable only from server-side code (also available per session
   *        as `context::server_store`). Opened on first use.
   */
  persistent_store& server_store() {
    return *stores_->server_store();
  }

  /**
   * @brief The registry owning the server store and the per-identity user
   *        stores. Server-side tools that edit a store (e.g. the server
   *        overlay's settings page) must go through it rather than opening
   *        the store files themselves, so they share the sessions' store
   *        instances instead of overwriting each other's writes.
   */
  const store_registry_ptr& stores() const noexcept {
    return stores_;
  }

  /// @brief See set_settings_admins().
  const std::set<std::string>& settings_admins() const noexcept {
    return settings_admins_;
  }

  /** @brief Stop the accept loop, render loop, and join all threads.
   *
   *  With `set_external_render_loop(true)`, there is no render thread to
   *  join, and `stop()` tears the renderer down itself if `run_frame()` has
   *  set it up but not yet torn it down -- so call `stop()` from the
   *  `run_frame()` thread in that mode.
   */
  void stop();

  /** @brief Returns true once the renderer signals it should close.
   *
   *  Useful for a standalone server process that wants to poll for shutdown
   *  without subclassing.  Becomes true when `renderer_->should_quit()` fires
   *  inside the render loop; stays true until `stop()` is called.
   */
  bool should_quit() const;

 protected:
  /** @brief Called on the worker thread after a client connects. */
  virtual void on_session_created(context& s) {
    (void)s;
  }

  /** @brief Called on the worker thread just before a client disconnects. */
  virtual void on_session_destroyed(context& s) {
    (void)s;
  }

 private:
  // Factory hook: construct the wish::context for a new session. Called by
  // bison::rmi::server::client_worker before the context is registered in
  // session_contexts() or locked by anything else.
  std::unique_ptr<bison::rmi::context> on_create_context(bison::key_t session_id) override;

  // Bridge bison's context-level hooks to wish session management.
  // Declared final so subclasses use the wish-level hooks above.
  void on_session_created(bison::rmi::context& ctx) override final;
  void on_session_destroyed(bison::rmi::context& ctx) override final;

  // Normalizes the identity, attaches its user store (see
  // docs/persistent-store.md) and, when persistent_sandboxes(), switches
  // the session's resource_dir to home().user_sandbox_dir(identity) -- see
  // src/context/DESIGN.md. No-op if the identity is empty or invalid (the
  // session stays anonymous: no user store, temp sandbox).
  void on_authenticated(bison::rmi::context& ctx, const std::string& identity) override final;

  // Receive formatted trace lines from the base class and forward to logger_.
  void on_print(bison::key_t session_id, const std::string& line) override;

  // Set/clear detail::current_context for the duration of each dispatch. The
  // base class (bison::rmi::server::client_worker) already holds the
  // per-session write lock for the whole dispatch, so these hooks no longer
  // need to acquire or release anything themselves. The render loop holds
  // the per-session read lock for the duration of each render_session call,
  // so dispatch and rendering remain serialised per-session without
  // blocking other sessions.
  void on_before_dispatch(bison::rmi::context& ctx) override;
  void on_after_dispatch(bison::rmi::context& ctx, bison::key_t op) noexcept override;

 protected:
  // Returns session-aware objects for protocol classes (__WishTemplate,
  // __WishFileSystem); falls back to plain instantiate otherwise. Not
  // `final`, and `protected` rather than `private`, so a project embedding
  // wish (e.g. genie) can override it to also special-case its own
  // session-scoped singleton services, calling wish::server::on_create_object()
  // for everything it doesn't itself recognize.
  bison::dynamic_ptr on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) override;

  void render_loop();
  // One render_loop() iteration (everything but the sleep); shared by the
  // internal loop and run_frame().
  void render_iteration();
  // The sessions, copied under a brief session_contexts() rlock. Lock a session
  // only through such a copy: a dispatch takes the map's lock while it holds
  // its session's (see on_create_object()), so the other order can deadlock.
  std::vector<sync_context_ptr> snapshot_sessions() const;
  // render_loop()'s sleep: input polling interval, cut short for a due frame.
  void sleep_until_next_iteration();
  bool slot_due(const frame_pacer& pacer, frame_pacer::clock::time_point now,
      frame_pacer::clock::duration period) const noexcept;

  // See set_external_render_loop()/run_frame().
  bool external_render_loop_{false};
  // run_frame()-thread-only: whether setup()/teardown() have run.
  bool external_setup_done_{false};
  bool external_teardown_done_{false};

  std::unique_ptr<renderer> renderer_;
  std::thread render_thread_;
  std::atomic<bool> running_{false};
  // Render-thread-only; caps render rate
  // independent of vsync (which may be unavailable/ineffective) so bursts
  // of low-level input (e.g. high-poll-rate mouse motion) can't drive the
  // frame rate arbitrarily high.
  frame_pacer render_pacer_;
  std::atomic<int> min_frame_interval_us_{1000000 / 60}; // see set_max_fps()
  // Render-thread-only latch: set when input activity is observed but the
  // frame-rate cap defers the actual render, so the deferred frame isn't
  // lost if no further input arrives before the cap allows rendering again.
  bool pending_render_{false};
  // Render-thread-only; holds renderer_->tick() at ~60 Hz (see its doc
  // comment), whether or not frames are drawn.
  frame_pacer tick_pacer_;
  logger_ptr logger_;
  bool allow_absolute_paths_{false};
  bool allow_url_fetch_{false};
  std::string default_theme_{"wish"};
  std::string default_language_;
  // See set_persistent_sandboxes(); unset: !network_transport_.
  std::optional<bool> persistent_sandboxes_;
  // True when the transport is a TCP/TLS listener; set by the constructor.
  bool network_transport_{false};
  // See set_settings_admins().
  std::set<std::string> settings_admins_;
  // Owns the server store and the per-identity user stores; see
  // set_home(). Replaced only before start().
  store_registry_ptr stores_{std::make_shared<store_registry>(wish_home{})};
};

} // namespace bdg::wish
