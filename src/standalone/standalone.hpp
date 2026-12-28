// MIT License © 2025 Binary Dice Games
/**
 * @file standalone.hpp
 * @brief wish::standalone: a wish client and its server in one process.
 */
#pragma once

#include <client/client.hpp>
#include <context/context.hpp>
#include <context/logger.hpp>
#include <context/persistent_store.hpp>
#include <server/renderer.hpp>
#include <server/server.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace bdg::wish {

class standalone;

namespace detail {

struct standalone_host;

/// @brief Owns the server half of a `standalone`. A base class rather than a
///        member so that it is built before, and destroyed after, the client.
class standalone_host_owner {
 protected:
  explicit standalone_host_owner(std::unique_ptr<renderer> r);
  ~standalone_host_owner();

  std::unique_ptr<standalone_host> host_;
};

} // namespace detail

/**
 * @brief Hosts a single wish UI session entirely in-process.
 *
 * A `wish::client` connected to a private `wish::server`, which owns the
 * renderer and the session's UI object tree. Both are the ordinary ones,
 * joined by a memory transport and a null serializer, so nothing is encoded.
 * Use the inherited client interface (`instantiate()`, `upload_file()`,
 * `set_style()`, ...) between `start()` and `stop()`.
 *
 * ## Usage
 *
 * ```cpp
 * bdg::wish::standalone sa{std::make_unique<my_renderer>(...)};
 * sa.start();
 * auto calc = sa.instantiate("wish"_key, "Bc"_key).get();
 * calc.onEvent("closed"_key, [](bison::dynamic) { ... });
 * // ... render loop runs on its own thread until the window closes ...
 * sa.destroy(std::move(calc));
 * sa.stop();
 * ```
 *
 * @note As with any `wish::client`, event handlers run one at a time on the
 *       client's event thread, not on the render thread. They may call the
 *       server and wait for the answer.
 */
class standalone : private detail::standalone_host_owner, public client {
 public:
  /// @param r Renderer used by the render loop; must not be null.
  explicit standalone(std::unique_ptr<renderer> r);

  ~standalone() override;

  standalone(const standalone&) = delete;
  standalone& operator=(const standalone&) = delete;
  standalone(standalone&&) = delete;
  standalone& operator=(standalone&&) = delete;

  /**
   * @brief Register wish classes, start the render thread, then open the
   *        session (fires `on_session_created`). Call once.
   */
  void start();

  /** @brief Close the session (fires `on_session_destroyed`) and stop the
   *         render thread. */
  void stop();

  /** @brief Returns true once the renderer signals it should close, and
   *         before `start()` and after `stop()`. */
  bool should_quit() const;

  /// @copydoc bdg::wish::server::set_logger
  void set_logger(logger_ptr logger);

  /**
   * @brief Allow widgets to reference files by absolute path.
   *
   * Safe here since there is only one, same-process, session -- see
   * `wish::server::set_allow_absolute_paths()` for the transport-mode caveat
   * this mirrors. Must be called before `start()`.
   */
  void set_allow_absolute_paths(bool allow);

  /**
   * @brief Identity of the session (see `docs/persistent-store.md`): the
   *        client connects to the server half with it.
   *
   * Normalized by the server (see `normalize_identity()`). A valid
   * identity gets its user store and, unless `set_persistent_sandboxes()`
   * turned it off, `home().user_sandbox_dir(identity)` as its sandbox.
   * Empty (default) or invalid: the session is anonymous -- no user store,
   * temp sandbox. Must be called before `start()`.
   */
  void set_user_identity(std::string identity) {
    user_identity_ = std::move(identity);
  }

  /// @copydoc bdg::wish::server::set_persistent_sandboxes
  /// The default here is on: a standalone session is always local.
  void set_persistent_sandboxes(bool enable);

  /// @copydoc bdg::wish::server::set_home
  void set_home(std::filesystem::path root);

  /// @copydoc bdg::wish::server::home
  const wish_home& home() const noexcept;

  /// @copydoc bdg::wish::server::server_store
  persistent_store& server_store();

  // ── Profiling, see bison::rmi::server ────────────────────────────────────

  /// @copydoc bdg::bison::rmi::server::enable_profiling
  void enable_profiling(std::filesystem::path output_dir);

  /// @copydoc bdg::bison::rmi::server::start_capture_now
  bool start_capture_now(std::string_view label);

  /// @copydoc bdg::bison::rmi::server::stop_capture_now
  void stop_capture_now();

  /// @copydoc bdg::bison::rmi::server::is_capture_active_now
  bool is_capture_active_now() const;

 protected:
  /**
   * @brief Called once by `start()`, on its thread, with services wired and
   *        the session's write lock held; do not wait for an operation in
   *        here. No object has been instantiated yet.
   */
  virtual void on_session_created(context& s) {
    (void)s;
  }

  /**
   * @brief Called once by `stop()`, on its thread, before the session closes
   *        and with its write lock held.
   */
  virtual void on_session_destroyed(context& s) {
    (void)s;
  }

  /**
   * @brief Construct the session's context. Override to attach a
   *        project-specific subclass of `wish::context`. Called by `start()`
   *        before the session exists: do not call any operation in here.
   * @param session_id Forwarded to `wish::context`'s constructor.
   */
  virtual std::unique_ptr<bison::rmi::context> on_create_context(bison::key_t session_id) {
    return std::make_unique<context>(session_id);
  }

  /**
   * @brief Returns session-aware objects for protocol classes; falls back to
   *        plain instantiation otherwise. Mirrors
   *        `wish::server::on_create_object()`: a project that embeds wish may
   *        override it for its own session-scoped singletons and call this one
   *        for everything else. Runs on the server's dispatch worker.
   */
  virtual bison::dynamic_ptr on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass);

  /**
   * @brief The session's context, for code that needs to lock it. Null before
   *        `start()`; stays valid after `stop()`.
   */
  sync_context_ptr session_context_ptr() const {
    return context_;
  }

  /// @brief Fires `on_session_created()`, then resolves the client's services.
  void on_connect() override;

 private:
  friend struct detail::standalone_host;

  // The session is opened and closed by start() and stop() only.
  using client::connect;
  using client::disconnect;
  using client::run;

  bool started_{false};
  std::string user_identity_;
  sync_context_ptr context_;
};

} // namespace bdg::wish
