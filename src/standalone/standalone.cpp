// MIT License © 2025 Binary Dice Games
/// @file standalone.cpp
/// @brief Implementation of wish::standalone.
#include <standalone/standalone.hpp>

#include <client/notification_rpc.hpp>
#include <client/style_rpc.hpp>
#include <client/user_store_rpc.hpp>
#include <context/file_service.hpp>
#include <server/registry.hpp>
#include <context/style_service.hpp>
#include <context/user_store_service.hpp>
#include <server/notification_service.hpp>
#include <ui/ui_descriptor.hpp>
#include <ui/ui_root.hpp>

#ifdef WISH_AUTOMATION_ENABLED
#include <automation/automation_service.hpp>
#endif

#ifdef WISH_MEDIA_ENABLED
#include <media/media_service.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::wish {

using namespace bison;

namespace {
// Thread-local per-dispatch write lock -- distinct symbol from server.cpp's
// equivalent (different translation unit, same purpose: serialize RMI
// handlers against rendering without blocking other standalone instances).
thread_local std::optional<context_wlock> tl_standalone_dispatch_wlock;
} // namespace

// ── standalone ────────────────────────────────────────────────────────────────

standalone::standalone(std::unique_ptr<renderer> r) : renderer_(std::move(r)) {}

standalone::~standalone() {
  if (running_.load(std::memory_order_acquire)) {
    try {
      stop();
    } catch (...) {
    }
  }
}

void standalone::start() {
  register_all();
  // Fires on_session_created() synchronously on this thread, before the
  // render thread starts -- so context_ is fully published (via the
  // happens-before edge of std::thread's own construction) with no need to
  // separately synchronize access to the context_ member itself.
  connect();
  running_.store(true, std::memory_order_release);
  render_thread_ = std::thread(&standalone::render_loop, this);
}

void standalone::stop() {
  running_.store(false, std::memory_order_release);
  disconnect(); // fires on_session_destroyed(), then stops the worker thread
  if (render_thread_.joinable())
    render_thread_.join();
}

bool standalone::should_quit() const {
  return !running_.load(std::memory_order_acquire);
}

void standalone::on_session_created(bison::rmi::context& ctx) {
  context_ = std::make_shared<sync_context>(std::in_place, on_create_context(ctx.session_id));
  {
    auto sess = context_wlock{*context_};
    sess->emit_event = ctx.emit_event;
    sess->allow_absolute_paths = allow_absolute_paths_;
    const std::string identity = normalize_identity(user_identity_);
    if (persistent_sandboxes_ && !identity.empty())
      sess->adopt_persistent_resource_dir(home().user_sandbox_dir(identity));
    sess->file_service = file_service::instantiate(sess->resource_dir);
    sess->style_service = style_service::instantiate();
    sess->logger_service = logger_;
    sess->server_store = stores_->server_store();
    sess->identity = identity;
    sess->settings_admin = true; // one local user, who owns the server store too
    if (auto store = stores_->user_store(identity)) {
      sess->user_store = store;
      sess->user_store_service = user_store_service::instantiate(std::move(store));
    }
    if (renderer_) {
      sess->notifications = renderer_->notifications();
      sess->notification_service = notification_service::instantiate(sess->notifications, identity);
    }
#ifdef WISH_AUTOMATION_ENABLED
    if (renderer_) {
      if (auto* backend = renderer_->as_automation_backend())
        sess->automation_service = automation_service::instantiate(backend, logger_);
    }
#endif
#ifdef WISH_MEDIA_ENABLED
    if (renderer_)
      sess->media_service = media::media_service::instantiate(sess->resource_dir, sess->allow_absolute_paths);
#endif
    on_session_created(*sess);
  }

  template_proxy_ = instantiate("wish"_key, "__WishTemplate"_key).get();
  fs_proxy_ = instantiate("wish"_key, "__WishFileSystem"_key).get();
  style_proxy_ = instantiate("wish"_key, "__WishStyle"_key).get();
  log_proxy_ = instantiate("wish"_key, "__WishLogger"_key).get();
  // Non-fatal: mirrors wish::client::on_connect()'s identical try/catch --
  // the active renderer may not support automation at all.
  try {
    automation_proxy_ = instantiate("wish"_key, "__WishAutomation"_key).get();
  } catch (...) {
    automation_proxy_.reset();
  }
  // Non-fatal: anonymous sessions have no user store (mirrors
  // wish::client::on_connect()).
  try {
    user_store_proxy_ = instantiate("wish"_key, "__WishUserStore"_key).get();
  } catch (...) {
    user_store_proxy_.reset();
  }
  // Non-fatal: without a renderer there is no notification service.
  try {
    notifications_proxy_ = instantiate("wish"_key, "__WishNotifications"_key).get();
  } catch (...) {
    notifications_proxy_.reset();
  }
  // Non-fatal: built without media support, or no renderer.
  try {
    media_proxy_ = std::make_shared<bison::rmi::proxy::dynamic>(instantiate("wish"_key, "__WishMedia"_key).get());
  } catch (...) {
    media_proxy_.reset();
  }
}

void standalone::on_session_destroyed(bison::rmi::context& ctx) {
  (void)ctx;
  if (!context_)
    return;
  auto lock = context_wlock{*context_};
  on_session_destroyed(*lock);
#ifdef WISH_MEDIA_ENABLED
  if (lock->media_service) {
    for (const auto& name : lock->media_service->names())
      lock->media_service->close(name);
  }
#endif
}

bison::dynamic_ptr standalone::on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
  if (context_ && detail::current_context) {
    if (auto svc = detail::find_singleton_service(*detail::current_context, klass, &ctx))
      return svc;
  }

  auto obj = bison::rmi::standalone::on_create_object(ctx, ns, klass);
  detail::init_session_object(obj, ctx, context_);
  return obj;
}

void standalone::on_before_dispatch(bison::rmi::context& /*ctx*/) {
  if (!context_)
    return;
  tl_standalone_dispatch_wlock.emplace(*context_);
  detail::current_context = &**tl_standalone_dispatch_wlock;
}

void standalone::on_after_dispatch(bison::rmi::context& /*ctx*/, bison::key_t op) noexcept {
  // A mutating op may have changed session state (properties, tree structure,
  // style); flag the session so the render loop redraws it. A purely
  // read-only op (OP_GET/OP_DESCRIBE/OP_DICTIONARY/OP_HELP) never changes
  // what's on screen -- skip the settle-frame bump so a polling client
  // doesn't pin the session at full framerate. See detail::is_read_only_op().
  if (tl_standalone_dispatch_wlock && !detail::is_read_only_op(op))
    (*tl_standalone_dispatch_wlock)->dirty.store(kDirtySettleFrames, std::memory_order_release);
  detail::current_context = nullptr;
  tl_standalone_dispatch_wlock.reset();
}

void standalone::render_loop() {
  if (renderer_)
    renderer_->setup();
  while (running_.load(std::memory_order_acquire)) {
    if (renderer_) {
      // poll_events() must run every iteration regardless of whether a
      // frame is drawn, so OS event queues are drained and window-close
      // requests are never delayed by an idle skip below.
      bool had_activity = renderer_->poll_events();

      // standalone embeds at most one session, so the "sessions" list
      // tick()/render_server_frame() see for chrome-extension purposes is
      // either empty or a single element. Built unconditionally (not just
      // when a frame draws) since tick() below needs it every iteration.
      std::vector<sync_context_ptr> sessions_snapshot;
      if (context_)
        sessions_snapshot.push_back(context_);

      // Simulation ticks at a steady ~60 Hz cadence regardless of whether a
      // frame actually gets drawn this iteration -- see renderer::tick()'s
      // doc comment. This is what lets render_on_demand() skip drawing
      // without also pausing whatever time-based state (e.g. genie's game
      // simulation) the app owns.
      // Ticks and frames are gated on the same `now` and time grid, so at
      // 60 fps every frame follows exactly one tick.
      static constexpr std::chrono::microseconds kTickPeriod{1000000 / 60};
      const auto now = frame_pacer::clock::now();
      if (tick_pacer_.due(now)) {
        tick_pacer_.advance(now, kTickPeriod);
        renderer_->tick(sessions_snapshot);
      }

#ifdef WISH_MEDIA_ENABLED
      // See the matching comment in wish::server::render_loop().
      media::pump_sessions(sessions_snapshot);
#endif

      // render_on_demand() renderers don't treat routine poll_events()
      // activity (WS traffic, resize, ...) as a reason to draw -- only
      // genuine dirty (RMI dispatch, the initial post-connect settle
      // window) or an explicit request_render() call does. Everything else
      // is unaffected.
      if (had_activity && !renderer_->render_on_demand())
        pending_render_ = true;
      if (renderer_->consume_render_request())
        pending_render_ = true;

      bool needs_render = pending_render_;
      if (!needs_render && context_)
        needs_render = context_rlock{*context_}->dirty.load(std::memory_order_acquire) > 0;

      if (renderer_->should_quit())
        running_.store(false, std::memory_order_release);

      // Cap the render rate independent of vsync (which may be unavailable
      // or a no-op on some drivers) so a burst of low-level input events
      // (e.g. a high-poll-rate mouse generating many motion events between
      // sleep_for ticks) can't drive full-tree ImGui rebuilds far above the
      // rate a display could even show. Sessions/input remain marked dirty,
      // so the deferred frame still happens as soon as the interval elapses.
      if (needs_render && !render_pacer_.due(now))
        needs_render = false; // pending_render_ stays set; retried next tick

      if (needs_render && running_.load(std::memory_order_acquire)) {
        pending_render_ = false;
        static constexpr std::chrono::microseconds kFramePeriod{1000000 / 60};
        render_pacer_.advance(now, kFramePeriod);
        renderer_->begin_frame();
        renderer_->render_server_frame(sessions_snapshot);
        // See the matching comment in wish::server::render_loop(): with no
        // embedded session, service_automation_queries(*sess) below never
        // runs, so a QUERY_TREE would hang forever without this.
        if (!context_)
          renderer_->service_automation_queries();
        if (context_) {
          std::vector<context::pending_event> events;
          std::unordered_map<bison::key_t, ui_root*, bison::key_t, bison::key_t> handlers;
          std::function<void(bison::key_t, bison::key_t, bison::dynamic)> client_emit;
          {
            auto sess = context_wlock{*context_};
            // Decrement dirty before rendering, not after (and not straight
            // to zero): a render function may re-set it (via the const
            // context& it's given) to request further redraws -- e.g. a
            // focused widget animating its own caret, or render_window()
            // confirming a requested modal close needs a couple more
            // frames. Decrementing first, rather than clearing to zero,
            // means that kind of mid-render bump survives this frame's own
            // decrement instead of being immediately stomped by it.
            int32_t d = sess->dirty.load(std::memory_order_relaxed);
            if (d > 0)
              sess->dirty.store(d - 1, std::memory_order_release);
            detail::current_context = &*sess;
            // Render DockLayout/DockSpaceViewport top-levels before every
            // other top-level object this frame. top_level_objects is an
            // unordered_map, so its iteration order is arbitrary and
            // otherwise uncontrolled -- if one of an app's own Windows
            // happened to render (and call its first-ever ImGui::Begin())
            // before the app's DockLayout/DockSpaceViewport got a chance to
            // realize the DockBuilder split for it this same frame, the
            // window's placement is already resolved for that frame before
            // DockBuilderDockWindow() ever runs, and ImGui's own dock-node
            // garbage collection then prunes the freshly-split, still-empty
            // nodes at end of frame -- permanently collapsing the intended
            // split into one shared tabbed node, since DockLayout applies
            // its layout at most once. See docs/dock-layout.md.
            for (const auto& [key, win] : sess->top_level_objects) {
              if (win && (win->class_key() == "DockLayout"_key || win->class_key() == "DockSpaceViewport"_key)) {
                sess->current_top_level_key = key;
                renderer_->render_session(*win, *sess);
              }
            }
            for (const auto& [key, win] : sess->top_level_objects) {
              // Host chrome classes are drawn by render_server_frame().
              if (win && win->class_key() != "DockLayout"_key && win->class_key() != "DockSpaceViewport"_key &&
                  !is_host_chrome_class(win->class_key())) {
                sess->current_top_level_key = key;
                renderer_->render_session(*win, *sess);
              }
            }
            sess->current_top_level_key = bison::key_t{};
            detail::current_context = nullptr;
            renderer_->service_automation_queries(*sess);
            events = std::move(sess->pending_events);
            handlers = sess->top_level_handlers;
            client_emit = sess->emit_event;
          }
          // Dispatch events with no lock held: handlers may modify session state.
          for (auto& ev : events) {
            if (client_emit) {
              try {
                client_emit(ev.id, ev.event_name, ev.payload);
              } catch (...) {
              } // caller may have torn things down between render and dispatch
            }
            if (ev.root_key.id != 0) {
              auto it = handlers.find(ev.root_key);
              if (it != handlers.end() && it->second)
                it->second->on_event(ev.id, ev.event_name, ev.payload);
            }
          }
          // Handlers dispatched above may have mutated session state (e.g.
          // added a widget in response to a click, or requested a modal
          // close that needs a couple more frames to actually take effect
          // -- see render_window()'s "__request_close__" handling) without
          // any further OS input arriving; force more renders so the
          // change reaches the screen instead of being skipped as idle.
          if (!events.empty())
            context_wlock{*context_}->dirty.store(kDirtySettleFrames, std::memory_order_release);
        }
        renderer_->render_server_overlay(sessions_snapshot);
        renderer_->end_frame();
        if (!renderer_->render_on_demand() && renderer_->wants_continuous_redraw())
          pending_render_ = true;
        if (renderer_->should_quit())
          running_.store(false, std::memory_order_release);
      }
    }
    // Wake exactly when a wanted frame is due; a fixed sleep would overshoot
    // the frame period.
    const bool pending =
        renderer_ && (pending_render_ || (context_ && context_rlock{*context_}->dirty.load(std::memory_order_acquire) > 0));
    std::this_thread::sleep_until(
        render_pacer_.wake_time(frame_pacer::clock::now(), std::chrono::milliseconds{5}, pending));
  }
  if (renderer_)
    renderer_->teardown();
}

// ── Wish-level convenience helpers (mirror wish::client) ──────────────────────

std::future<void> standalone::register_template(bison::key_t name, bison::dynamic descriptor) {
  return std::async(std::launch::async, [this, name, d = std::move(descriptor)]() mutable {
    dynamic args;
    args["name"_key] = name;
    args["descriptor"_key] = dynamic_ptr{std::move(d)};
    template_proxy_->call("register"_key, std::move(args)).get();
  });
}

std::future<void> standalone::register_template_from_json(bison::key_t name, const std::string& json) {
  auto tr = translations();
  return register_template(name, import_descriptor_json(json, tr.get()));
}

std::future<void> standalone::register_template_from_yaml(bison::key_t name, const std::string& yaml) {
  auto tr = translations();
  return register_template(name, import_descriptor_yaml(yaml, tr.get()));
}

void standalone::set_translations(translation_map map) {
  *translations_.wlock() = std::make_shared<const translation_map>(std::move(map));
}

std::shared_ptr<const translation_map> standalone::translations() const {
  return *translations_.rlock();
}

std::string standalone::language() const {
  return *language_.rlock();
}

std::string standalone::translate(std::string_view text) const {
  return translate_text(text, *translations());
}

std::future<void> standalone::set_language(const std::string& lang) {
  if (!is_valid_language_code(lang))
    throw std::invalid_argument("wish: invalid language code '" + lang + "'");
  *language_.wlock() = lang;
  return std::async(std::launch::async, [this, lang]() {
    dynamic args;
    args["lang"_key] = lang;
    // oneway=true: same reasoning as set_style_preset below.
    template_proxy_->call("set_language"_key, std::move(args), true).get();
  });
}

namespace {
constexpr std::size_t kStandaloneFileChunkSize = 1u << 20; // 1 MiB
} // namespace

std::future<void>
standalone::upload_file(const std::string& name, const std::string& data, transfer_progress_callback on_progress) {
  if (!on_progress) {
    return std::async(std::launch::async, [this, name, data]() {
      dynamic args;
      args["name"_key] = name;
      args["data"_key] = data;
      fs_proxy_->call("upload"_key, std::move(args)).get();
    });
  }
  return std::async(std::launch::async, [this, name, data, on_progress]() {
    std::uint64_t total = data.size();
    std::uint64_t sent = 0;
    bool first = true;
    for (std::size_t pos = 0; pos == 0 || pos < data.size(); pos += kStandaloneFileChunkSize) {
      auto n = std::min<std::size_t>(kStandaloneFileChunkSize, data.size() - pos);
      bool eof = pos + n >= data.size();

      dynamic args;
      args["name"_key] = name;
      args["data"_key] = data.substr(pos, n);
      args["first"_key] = first;
      args["eof"_key] = eof;
      fs_proxy_->call("upload_chunk"_key, std::move(args)).get();

      sent += n;
      if (on_progress)
        on_progress(sent, total);

      first = false;
      if (eof)
        break;
    }
  });
}

std::future<std::string> standalone::download_file(const std::string& name, transfer_progress_callback on_progress) {
  if (!on_progress) {
    return std::async(std::launch::async, [this, name]() -> std::string {
      dynamic args;
      args["name"_key] = name;
      auto result = fs_proxy_->call("download"_key, std::move(args)).get();
      return result.as<std::string>("result"_key);
    });
  }
  return std::async(std::launch::async, [this, name, on_progress]() -> std::string {
    std::string result_data;
    int32_t offset = 0;
    for (;;) {
      dynamic args;
      args["name"_key] = name;
      args["offset"_key] = offset;
      args["max_size"_key] = static_cast<int32_t>(kStandaloneFileChunkSize);
      auto result = fs_proxy_->call("download_chunk"_key, std::move(args)).get();

      auto chunk = result.as<std::string>("data"_key);
      bool eof = result.as<bool>("eof"_key);
      auto total = static_cast<std::uint64_t>(result.as<int32_t>("total"_key));
      if (!chunk.empty()) {
        result_data.append(chunk);
        offset += static_cast<int32_t>(chunk.size());
      }
      if (on_progress)
        on_progress(static_cast<std::uint64_t>(offset), total);
      if (eof)
        break;
    }
    return result_data;
  });
}

std::future<std::string> standalone::create_temp_dir(const std::string& qualified_app) {
  return std::async(std::launch::async, [this, qualified_app]() -> std::string {
    dynamic args;
    args["app"_key] = qualified_app;
    return fs_proxy_->call("create_temp_dir"_key, std::move(args)).get().as<std::string>("result"_key);
  });
}

std::future<bool> standalone::sync_resource_package(
    const std::string& name,
    const std::filesystem::path& local_zip,
    const std::string& dest_path,
    transfer_progress_callback on_progress,
    resource_sync_callback on_done) {
  return std::async(std::launch::async, [this, name, local_zip, dest_path, on_progress, on_done]() {
    return detail::run_resource_sync(*fs_proxy_, name, local_zip, dest_path, on_progress, on_done);
  });
}

std::future<std::vector<theme_info>> standalone::list_themes() {
  return std::async(std::launch::async, [this]() { return detail::list_themes_sync(*style_proxy_); });
}

std::future<void> standalone::set_style_preset(const std::string& name) {
  return std::async(std::launch::async, [this, name]() {
    dynamic args;
    args["name"_key] = name;
    // oneway=true: same reasoning as wish::client::set_style_preset -- lets
    // the call be made safely from within event callbacks on the render
    // thread, which would otherwise deadlock waiting for its own response.
    style_proxy_->call("preset"_key, std::move(args), true).get();
  });
}

std::future<void> standalone::set_style(bison::dynamic params) {
  return std::async(std::launch::async, [this, p = std::move(params)]() mutable {
    style_proxy_->call("set"_key, std::move(p), true).get();
  });
}

std::future<bison::dynamic> standalone::get_style() {
  return std::async(std::launch::async, [this]() -> dynamic { return style_proxy_->call("get"_key, dynamic{}).get(); });
}

std::future<std::optional<dynamic>> standalone::user_store_get(const std::string& name) {
  return std::async(std::launch::async, [this, name]() -> std::optional<dynamic> {
    detail::require_user_store(user_store_proxy_);
    return detail::user_store_get_sync(*user_store_proxy_, name);
  });
}

std::future<void> standalone::user_store_set(const std::string& name, dynamic value) {
  return std::async(std::launch::async, [this, name, value = std::move(value)]() mutable {
    detail::require_user_store(user_store_proxy_);
    detail::user_store_set_sync(*user_store_proxy_, name, std::move(value));
  });
}

std::future<bool> standalone::user_store_erase(const std::string& name) {
  return std::async(std::launch::async, [this, name]() -> bool {
    detail::require_user_store(user_store_proxy_);
    return detail::user_store_erase_sync(*user_store_proxy_, name);
  });
}

std::future<std::vector<std::string>> standalone::user_store_keys() {
  return std::async(std::launch::async, [this]() -> std::vector<std::string> {
    detail::require_user_store(user_store_proxy_);
    return detail::user_store_keys_sync(*user_store_proxy_);
  });
}

std::future<void> standalone::describe_setting(const settings::setting_info& info) {
  settings::check(info);
  return std::async(std::launch::async, [this, info]() {
    detail::require_user_store(user_store_proxy_);
    auto lock = describe_lock_.wlock();
    detail::describe_setting_sync(*user_store_proxy_, info);
  });
}

std::future<void> standalone::describe_settings_category(const settings::category_info& info) {
  settings::check(info);
  return std::async(std::launch::async, [this, info]() {
    detail::require_user_store(user_store_proxy_);
    auto lock = describe_lock_.wlock();
    detail::describe_category_sync(*user_store_proxy_, info);
  });
}

std::future<uint64_t> standalone::notify(const notification& n) {
  return std::async(std::launch::async, [this, n]() {
    detail::require_notifications(notifications_proxy_);
    return detail::notify_sync(*notifications_proxy_, n);
  });
}

std::future<bool> standalone::dismiss_notification(uint64_t id) {
  return std::async(std::launch::async, [this, id]() {
    detail::require_notifications(notifications_proxy_);
    return detail::dismiss_notification_sync(*notifications_proxy_, id);
  });
}

std::future<media_player> standalone::open_media(
    const std::string& name, const std::string& path, const media_options& options) {
  return std::async(std::launch::async, [this, service = media_proxy_, name, path, options]() {
    return detail::open_media_sync(service, [this](bison::key_t id) { return make_proxy(id); }, name, path, options);
  });
}

std::future<void> standalone::log(const std::string& level, const std::string& msg) {
  return std::async(std::launch::async, [this, level, msg]() {
    dynamic args;
    args["level"_key] = level;
    args["msg"_key] = msg;
    // oneway=true: log messages are fire-and-forget to avoid blocking callers.
    log_proxy_->call("log"_key, std::move(args), true).get();
  });
}

std::future<void> standalone::log_debug(const std::string& msg) {
  return log("debug", msg);
}
std::future<void> standalone::log_info(const std::string& msg) {
  return log("info", msg);
}
std::future<void> standalone::log_warn(const std::string& msg) {
  return log("warn", msg);
}
std::future<void> standalone::log_error(const std::string& msg) {
  return log("error", msg);
}

// ── Automation helpers (mirror wish::client) ──────────────────────────────────

namespace {
void require_automation(const std::optional<bison::rmi::proxy::dynamic>& proxy) {
  if (!proxy)
    throw std::logic_error(
        "wish::standalone: this renderer does not support automation "
        "(see wish::standalone::automation_supported())");
}
} // namespace

std::future<std::string> standalone::get_automation_tree(const std::string& root) {
  return std::async(std::launch::async, [this, root]() -> std::string {
    require_automation(automation_proxy_);
    dynamic args;
    if (!root.empty())
      args["root"_key] = root;
    auto result = automation_proxy_->call("get_tree"_key, std::move(args)).get();
    return result.as<std::string>("json"_key);
  });
}

std::future<std::string> standalone::get_automation_logs() {
  return std::async(std::launch::async, [this]() -> std::string {
    require_automation(automation_proxy_);
    auto result = automation_proxy_->call("get_logs"_key, dynamic{}).get();
    return result.as<std::string>("json"_key);
  });
}

std::future<std::vector<uint8_t>> standalone::take_screenshot() {
  return std::async(std::launch::async, [this]() -> std::vector<uint8_t> {
    require_automation(automation_proxy_);
    auto result = automation_proxy_->call("screenshot"_key, dynamic{}).get();
    auto data = result.as<std::string>("data"_key);
    return std::vector<uint8_t>(data.begin(), data.end());
  });
}

std::future<void> standalone::inject_mouse_move(float x, float y) {
  return std::async(std::launch::async, [this, x, y]() {
    require_automation(automation_proxy_);
    dynamic args;
    args["x"_key] = x;
    args["y"_key] = y;
    automation_proxy_->call("mouse_move"_key, std::move(args), true).get();
  });
}

std::future<void> standalone::inject_mouse_button(int button, bool down) {
  return std::async(std::launch::async, [this, button, down]() {
    require_automation(automation_proxy_);
    dynamic args;
    args["button"_key] = static_cast<int32_t>(button);
    args["down"_key] = down;
    automation_proxy_->call("mouse_button"_key, std::move(args), true).get();
  });
}

std::future<void> standalone::inject_key(int keycode, bool down) {
  return std::async(std::launch::async, [this, keycode, down]() {
    require_automation(automation_proxy_);
    dynamic args;
    args["keycode"_key] = static_cast<int32_t>(keycode);
    args["down"_key] = down;
    automation_proxy_->call("key_event"_key, std::move(args), true).get();
  });
}

std::future<void> standalone::inject_text(const std::string& utf8) {
  return std::async(std::launch::async, [this, utf8]() {
    require_automation(automation_proxy_);
    dynamic args;
    args["utf8"_key] = utf8;
    automation_proxy_->call("text_input"_key, std::move(args), true).get();
  });
}

} // namespace bdg::wish
