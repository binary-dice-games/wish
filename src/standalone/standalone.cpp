// MIT License © 2025 Binary Dice Games
/// @file standalone.cpp
/// @brief Implementation of wish::standalone.
#include <auth/local_auth_module.hpp>
#include <standalone/standalone.hpp>

#include "src/rmi/transport/memory_transport.hpp"

#include <utility>

namespace bdg::wish {

namespace detail {

/// The server half: forwards the object factories to the `standalone` that
/// owns it.
struct standalone_host {
  class host_server : public server {
   public:
    host_server(
        bison::rmi::transport::server_transport_iface& transport,
        std::unique_ptr<renderer> r,
        bison::rmi::shared::serializer_ptr serializer)
        : server(transport, std::move(r), std::move(serializer)) {}

    /// Set by start(), before the first session can arrive.
    standalone* owner = nullptr;

    bison::dynamic_ptr create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
      return server::on_create_object(ctx, ns, klass);
    }

   protected:
    std::unique_ptr<bison::rmi::context> on_create_context(bison::key_t session_id) override {
      return owner->on_create_context(session_id);
    }

    void on_session_created(context& s) override {
      // One local user, who owns the server store too. A session with an
      // identity gets this from set_settings_admins() instead.
      s.settings_admin = true;
    }

    bison::dynamic_ptr on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) override {
      return owner->on_create_object(ctx, ns, klass);
    }
  };

  explicit standalone_host(std::unique_ptr<renderer> r) : srv(transport, std::move(r), serializer) {
    srv.set_max_dispatch_workers(1);
  }

  const bison::rmi::shared::serializer_ptr serializer = std::make_shared<bison::rmi::shared::null_serializer>();
  bison::rmi::transport::memory_server_transport transport;
  host_server srv;
};

standalone_host_owner::standalone_host_owner(std::unique_ptr<renderer> r)
    : host_(std::make_unique<standalone_host>(std::move(r))) {}
standalone_host_owner::~standalone_host_owner() = default;

} // namespace detail

// ── Lifecycle ─────────────────────────────────────────────────────────────────

standalone::standalone(std::unique_ptr<renderer> r)
    : standalone_host_owner(std::move(r)), client(host_->transport.connect(), host_->serializer) {}

standalone::~standalone() {
  try {
    stop();
  } catch (...) {
  }
}

void standalone::start() {
  host_->srv.owner = this;
  host_->srv.set_settings_admins({user_identity_});
  host_->srv.start(std::make_shared<local_auth_module>(user_identity_));
  started_ = true;
  try {
    connect();
  } catch (...) {
    stop();
    throw;
  }
}

void standalone::stop() {
  if (!std::exchange(started_, false))
    return;
  if (context_)
    on_session_destroyed(*context_wlock{*context_});
  disconnect();
  host_->srv.stop();
}

bool standalone::should_quit() const {
  return host_->srv.should_quit();
}

void standalone::on_connect() {
  {
    auto contexts = host_->srv.session_contexts().rlock();
    context_ = contexts->begin()->second; // the only client is this one
  }
  on_session_created(*context_wlock{*context_});
  client::on_connect();
}

bison::dynamic_ptr standalone::on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
  return host_->srv.create_object(ctx, ns, klass);
}

// ── Server settings ───────────────────────────────────────────────────────────

void standalone::set_logger(logger_ptr logger) {
  host_->srv.set_logger(std::move(logger));
}

void standalone::set_allow_absolute_paths(bool allow) {
  host_->srv.set_allow_absolute_paths(allow);
}

void standalone::set_persistent_sandboxes(bool enable) {
  host_->srv.set_persistent_sandboxes(enable);
}

void standalone::set_home(std::filesystem::path root) {
  host_->srv.set_home(std::move(root));
}

const wish_home& standalone::home() const noexcept {
  return host_->srv.home();
}

persistent_store& standalone::server_store() {
  return host_->srv.server_store();
}

// ── Profiling ─────────────────────────────────────────────────────────────────

void standalone::enable_profiling(std::filesystem::path output_dir) {
  host_->srv.enable_profiling(std::move(output_dir));
}

bool standalone::start_capture_now(std::string_view label) {
  return host_->srv.start_capture_now(label);
}

void standalone::stop_capture_now() {
  host_->srv.stop_capture_now();
}

bool standalone::is_capture_active_now() const {
  return host_->srv.is_capture_active_now();
}

} // namespace bdg::wish
