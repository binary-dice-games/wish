// MIT License © 2025 Binary Dice Games
#include <gtest/gtest.h>

#include <context/logger.hpp>
#include <server/registry.hpp>
#include <server/server.hpp>
#include <ui/ui_descriptor.hpp>

#include "free_port_server.hpp"
#include "src/rmi/rmi.hpp"
#include "src/rmi/transport/socket_transport.hpp"
#include "src/rmi/transport/tls_socket_transport.hpp"
#include "tests/tls_test_certs.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;
namespace wish = bdg::wish;

// ── Test server subclasses ────────────────────────────────────────────────────

class tracking_server : public wish::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : wish::server(t, std::move(r)) {}

  std::atomic<int> created_count{0};
  std::atomic<int> destroyed_count{0};
  wish::context* last_session{nullptr};

 protected:
  void on_session_created(wish::context& s) override {
    last_session = &s;
    created_count.fetch_add(1, std::memory_order_release);
  }
  void on_session_destroyed(wish::context& s) override {
    (void)s;
    destroyed_count.fetch_add(1, std::memory_order_release);
  }
};

class multi_tracking_server : public wish::server {
 public:
  multi_tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : wish::server(t, std::move(r)) {}

  std::atomic<int> created_count{0};
  std::mutex sessions_mutex;
  std::vector<wish::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    std::lock_guard<std::mutex> lk(sessions_mutex);
    sessions.push_back(&s);
    created_count.fetch_add(1, std::memory_order_release);
  }
};

// ── Tests ─────────────────────────────────────────────────────────────────────

// ── Lifecycle ─────────────────────────────────────────────────────────────────

TEST(ServerTest, StartStopDoesNotHang) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();
  srv.stop();
}

// ── Profiling ─────────────────────────────────────────────────────────────────

TEST(ServerTest, ProfilingCapturesAndWritesTraceFile) {
  auto tmp_dir = std::filesystem::temp_directory_path() / "wish_profiling_test";
  std::filesystem::remove_all(tmp_dir);
  std::filesystem::create_directories(tmp_dir);

  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.enable_profiling(tmp_dir);
  srv.start();
  ASSERT_TRUE(srv.start_capture_now("test"));
  // Let render_loop's BISON_TRACE_SCOPE calls tick and flush at least once
  // (recorder flushes every ~200ms); no externally observable state to poll
  // for "a flush happened" short of test-only hooks, so a coarse sleep is
  // used here (this is a wiring smoke test, not a timing-sensitive unit
  // test -- bison's own tests/rmi_profiler_tests.cpp covers flush timing).
  std::this_thread::sleep_for(std::chrono::milliseconds{300});
  srv.stop_capture_now();
  srv.stop();

  int file_count = 0;
  std::filesystem::path trace_file;
  for (auto& entry : std::filesystem::directory_iterator(tmp_dir)) {
    if (entry.path().extension() == ".perfetto-trace") {
      file_count++;
      trace_file = entry.path();
    }
  }
  ASSERT_EQ(file_count, 1);
  EXPECT_GT(std::filesystem::file_size(trace_file), 0u);

  std::filesystem::remove_all(tmp_dir);
}

TEST(ServerTest, StartCaptureNowIsNoopWithoutProfilingEnabled) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();
  EXPECT_FALSE(srv.start_capture_now("test"));
  EXPECT_FALSE(srv.is_capture_active_now());
  srv.stop();
}

// ── Session lifecycle ─────────────────────────────────────────────────────────

TEST(ServerTest, ClientConnectTriggersOnSessionCreated) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();
    // on_session_created fires during accept() — before connect() returns
    EXPECT_EQ(srv.created_count.load(std::memory_order_acquire), 1);
    EXPECT_NE(srv.last_session, nullptr);
    c.disconnect();
  }

  srv.stop();
}

TEST(ServerTest, ClientDisconnectTriggersOnSessionDestroyed) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();
    c.disconnect();
  }

  // stop() joins all bison workers; on_session_destroyed has fired by then
  srv.stop();
  EXPECT_EQ(srv.destroyed_count.load(std::memory_order_acquire), 1);
}

// ── RMI operations ────────────────────────────────────────────────────────────

TEST(ServerTest, InstantiateWindowSucceeds) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    auto proxy = c.instantiate("wish"_key, "Window"_key).get();
    EXPECT_TRUE(proxy.valid());
    EXPECT_NE(proxy.id(), 0u);

    c.disconnect();
  }

  srv.stop();
}

TEST(ServerTest, SetAppliesFieldValue) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    auto proxy = c.instantiate("wish"_key, "Window"_key).get();

    dynamic fields;
    fields["title"_key] = std::string{"Hello"};
    bool ok = proxy.set(std::move(fields)).get();
    EXPECT_TRUE(ok);

    // Verify the field was actually applied by reading it back.
    auto snapshot = proxy.get().get();
    EXPECT_EQ(snapshot.as<std::string>("title"_key), "Hello");

    c.disconnect();
  }

  srv.stop();
}

// ── Multiple clients ──────────────────────────────────────────────────────────

TEST(ServerTest, TwoClientsGetSeparateSessions) {
  memory_server_transport transport;
  multi_tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c1{transport.connect()};
    client c2{transport.connect()};

    c1.connect();
    c2.connect();

    EXPECT_EQ(srv.created_count.load(std::memory_order_acquire), 2);

    {
      std::lock_guard<std::mutex> lk(srv.sessions_mutex);
      ASSERT_EQ(srv.sessions.size(), 2u);
      EXPECT_NE(srv.sessions[0], srv.sessions[1]);
      EXPECT_NE(srv.sessions[0]->session_id, srv.sessions[1]->session_id);
    }

    c1.disconnect();
    c2.disconnect();
  }

  srv.stop();
}

// ── Lock order ────────────────────────────────────────────────────────────────

namespace {

/// Idle once the sessions are drawn. Pauses the render loop once, between its
/// last look at the sessions in an idle iteration and the sleep that follows.
class pausing_renderer : public wish::null_renderer {
 public:
  bool poll_events() override {
    return false;
  }
  bool should_quit() const override {
    if (armed.exchange(false)) {
      paused.set_value();
      resume.get_future().wait();
    }
    return false;
  }

  mutable std::atomic<bool> armed{false};
  mutable std::promise<void> paused, resume;
};

} // namespace

// The render loop must not wait for a session while it holds the sessions map:
// a dispatch locks them the other way round, so both would wait forever once a
// client connects or leaves (which needs the map for itself).
TEST(ServerTest, ABusySessionDoesNotBlockTheSessionsMap) {
  memory_server_transport transport;
  auto owned_renderer = std::make_unique<pausing_renderer>();
  pausing_renderer& renderer = *owned_renderer;
  multi_tracking_server srv{transport, std::move(owned_renderer)};
  srv.start();
  {
    client c{transport.connect()};
    c.connect();
    wish::sync_context_ptr busy;
    {
      auto contexts = srv.session_contexts().rlock();
      ASSERT_EQ(contexts->size(), 1u);
      busy = contexts->begin()->second;
    }
    // Once nothing is left to draw, the loop looks at the session as it goes to sleep.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (wish::context_rlock { *busy } -> dirty.load(std::memory_order_acquire) > 0) {
      ASSERT_LT(std::chrono::steady_clock::now(), deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto paused = renderer.paused.get_future();
    renderer.armed = true;
    ASSERT_EQ(paused.wait_for(std::chrono::seconds(10)), std::future_status::ready);

    std::future<void> map_free;
    {
      wish::context_wlock in_dispatch{*busy};
      renderer.resume.set_value();
      std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the loop reaches the session
      map_free = std::async(std::launch::async, [&srv] { auto contexts = srv.session_contexts().wlock(); });
      EXPECT_EQ(map_free.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    }
    map_free.wait();
    c.disconnect();
  }
  srv.stop();
}

// ── MenuBarExtension splice / skip-double-render ────────────────────────────
//
// Covers the extensible-chrome design: a session's MenuBarExtension
// top-level object must be visible to render_server_frame() (so a host
// renderer can splice its children into the server's own menu bar) but must
// NOT also be drawn by the normal per-session render_session() path, or it
// would be double-rendered as a standalone window.

namespace {

// Records every render_server_frame()/render_session() call so a test can
// assert on which sessions/classes were seen by each path, without needing a
// real ImGui backend.
class recording_renderer : public wish::renderer {
 public:
  std::mutex mtx;
  std::condition_variable cv;
  int server_frame_calls = 0;
  size_t last_sessions_seen = 0;
  bool menu_bar_extension_seen_by_server_frame = false;
  std::vector<bdg::bison::key_t> render_session_classes;

  void begin_frame() override {}
  void end_frame() override {}

  void render_server_frame(const std::vector<wish::sync_context_ptr>& sessions) override {
    // Before locking mtx: render_node() locks it with the session locked.
    bool extension_seen = false;
    for (const auto& sync_ctx : sessions) {
      auto sess = wish::context_rlock{*sync_ctx};
      for (const auto& [key, win] : sess->top_level_objects) {
        if (win && win->as<bdg::bison::key_t>(dynamic::CLASS) == bdg::bison::key_t{"MenuBarExtension"})
          extension_seen = true;
      }
    }
    std::lock_guard<std::mutex> lk(mtx);
    ++server_frame_calls;
    last_sessions_seen = sessions.size();
    menu_bar_extension_seen_by_server_frame |= extension_seen;
    cv.notify_all();
  }

  void render_node(const wish::ui_element& node, const wish::context& s) override {
    // render_session() (the base's default, un-overridden here) calls
    // render_node() once per top-level root; recurses into children for a
    // full tree walk, mirroring counting_renderer in test_renderer.cpp.
    std::lock_guard<std::mutex> lk(mtx);
    render_session_classes.push_back(node.as<bdg::bison::key_t>(dynamic::CLASS));
    wish::render_children(*this, node, s);
  }
};

// Registers and instantiates a one-node-root template (via __WishTemplate,
// the same RMI mechanism wish_desktop::build_chrome() uses) so its root
// lands in the session's top_level_objects.
void instantiate_template(client& c, const std::string& name, const std::string& descriptor_json) {
  auto tmpl = c.instantiate("wish"_key, "__WishTemplate"_key).get();

  dynamic reg_args;
  reg_args["name"_key] = bdg::bison::key_t{name};
  reg_args["descriptor"_key] = dynamic_ptr{wish::import_descriptor_json(descriptor_json)};
  tmpl.call("register"_key, std::move(reg_args)).get();

  dynamic inst_args;
  inst_args["name"_key] = bdg::bison::key_t{name};
  tmpl.call("instantiate"_key, std::move(inst_args)).get();
}

} // namespace

TEST(ServerTest, MenuBarExtensionSplicedNotDoubleRendered) {
  memory_server_transport transport;
  auto rec_owner = std::make_unique<recording_renderer>();
  recording_renderer& rec = *rec_owner;
  wish::server srv{transport, std::move(rec_owner)};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    instantiate_template(c, "__test_menu_ext", R"json({
      "type": "MenuBarExtension",
      "children": { "m_file": { "type": "Menu", "label": "File" } }
    })json");
    instantiate_template(c, "__test_window", R"json({ "type": "Window", "title": "Plain" })json");

    // Wait for the render loop to observe both top-level objects and draw at
    // least one frame; render_loop() ticks every 5ms and only redraws when a
    // session is dirty (set by on_after_dispatch() after the calls above).
    {
      std::unique_lock<std::mutex> lk(rec.mtx);
      ASSERT_TRUE(rec.cv.wait_for(lk, std::chrono::seconds{2}, [&] {
        return rec.server_frame_calls > 0 && rec.menu_bar_extension_seen_by_server_frame &&
            !rec.render_session_classes.empty();
      }));
    }

    {
      std::lock_guard<std::mutex> lk(rec.mtx);
      // render_server_frame() must see the session so it can splice the
      // MenuBarExtension's children into the host menu bar.
      EXPECT_GT(rec.last_sessions_seen, size_t{0});
      EXPECT_TRUE(rec.menu_bar_extension_seen_by_server_frame);

      // The per-session render_session() path must have drawn the plain
      // Window root, but never the MenuBarExtension root -- it is only ever
      // reached via render_server_frame()'s splice, never as a standalone
      // top-level window.
      bool window_rendered = false;
      bool extension_rendered_standalone = false;
      for (const bdg::bison::key_t& cls : rec.render_session_classes) {
        if (cls == "Window"_key)
          window_rendered = true;
        if (cls == "MenuBarExtension"_key)
          extension_rendered_standalone = true;
      }
      EXPECT_TRUE(window_rendered);
      EXPECT_FALSE(extension_rendered_standalone);
    }

    c.disconnect();
  }

  srv.stop();
}

// ── Server overlay hook and notifications ───────────────────────────────────
//
// render_server_overlay() runs once per drawn frame after every session (so
// an overlay or a toast covers the clients' windows), and every session
// shares the renderer's notification center.

namespace {

class overlay_recording_renderer : public wish::renderer {
 public:
  std::mutex mtx;
  std::condition_variable cv;
  bool overlay_after_session = false;
  bool session_shares_notifications = false;

  void begin_frame() override {
    std::lock_guard<std::mutex> lk(mtx);
    session_rendered_ = false;
  }
  void end_frame() override {}

  void render_node(const wish::ui_element&, const wish::context& s) override {
    std::lock_guard<std::mutex> lk(mtx);
    session_rendered_ = true;
    if (s.notifications && s.notifications == notifications())
      session_shares_notifications = true;
  }

  void render_server_overlay(const std::vector<wish::sync_context_ptr>& sessions) override {
    std::lock_guard<std::mutex> lk(mtx);
    if (session_rendered_ && !sessions.empty())
      overlay_after_session = true;
    cv.notify_all();
  }

 private:
  bool session_rendered_ = false;
};

} // namespace

TEST(ServerTest, OverlayHookRunsAfterSessionsAndSessionsShareNotifications) {
  memory_server_transport transport;
  auto rec_owner = std::make_unique<overlay_recording_renderer>();
  overlay_recording_renderer& rec = *rec_owner;
  wish::server srv{transport, std::move(rec_owner)};
  srv.start();
  {
    client c{transport.connect()};
    c.connect();
    instantiate_template(c, "__test_overlay_window", R"json({ "type": "Window", "title": "Plain" })json");
    {
      std::unique_lock<std::mutex> lk(rec.mtx);
      ASSERT_TRUE(rec.cv.wait_for(lk, std::chrono::seconds{2}, [&] {
        return rec.overlay_after_session && rec.session_shares_notifications;
      }));
    }
    c.disconnect();
  }
  srv.stop();
}

// ── RMI trace verbosity ──────────────────────────────────────────────────────
//
// set_logger() maps the logger's log_level onto bison's trace hooks:
//  - below `info`  : per-request trace lines are not produced at all;
//  - `info`+       : envelope-metadata trace lines are produced;
//  - `trace`       : those lines also carry decoded payloads (`args=`, `set`
//                    values, response bodies).

namespace {

// Captures every trace line wish::server hands to on_print().
class print_capturing_server : public wish::server {
 public:
  print_capturing_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r)
      : wish::server(t, std::move(r)) {}

  std::mutex mtx;
  std::string joined_lines;

 protected:
  void on_print(bdg::bison::key_t /*sid*/, const std::string& line) override {
    std::lock_guard<std::mutex> lk(mtx);
    joined_lines += line;
    joined_lines += '\n';
  }
};

std::string capture_trace_with_logger(wish::log_level level) {
  wish::register_all();
  auto lg = std::make_shared<wish::logger>(
      dynamic::instantiate("wish"_key, "__WishLogger"_key), level, std::filesystem::path{});

  memory_server_transport transport;
  print_capturing_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.set_logger(lg);
  srv.start();

  {
    client c{transport.connect()};
    c.connect();
    auto proxy = c.instantiate("wish"_key, "Window"_key).get();
    dynamic fields;
    fields["title"_key] = std::string{"TRACE_SENTINEL"};
    proxy.set(std::move(fields)).get();
    c.disconnect();
  }

  srv.stop();
  std::lock_guard<std::mutex> lk(srv.mtx);
  return srv.joined_lines;
}

} // namespace

TEST(ServerTest, NoneLevelSuppressesPerRequestTrace) {
  const std::string out = capture_trace_with_logger(wish::log_level::none);
  EXPECT_EQ(out.find("class=Window"), std::string::npos); // no instantiate trace
  EXPECT_EQ(out.find("method="), std::string::npos);
  EXPECT_EQ(out.find("TRACE_SENTINEL"), std::string::npos);
}

TEST(ServerTest, InfoLevelTracesMetadataWithoutPayloads) {
  const std::string out = capture_trace_with_logger(wish::log_level::info);
  EXPECT_NE(out.find("[rmi]"), std::string::npos);
  EXPECT_NE(out.find("class=Window"), std::string::npos);
  EXPECT_EQ(out.find("TRACE_SENTINEL"), std::string::npos);
  EXPECT_EQ(out.find("args="), std::string::npos);
}

TEST(ServerTest, TraceLevelIncludesDecodedPayloads) {
  const std::string out = capture_trace_with_logger(wish::log_level::trace);
  EXPECT_NE(out.find("TRACE_SENTINEL"), std::string::npos);
}

// ── TLS transport (transport=tls) ─────────────────────────────────────────────
//
// Exercises the wiring added for server_app/client_app's --transport=tls (see
// docs/tls.md in bison): wish::server::start()'s listen_params argument must
// actually reach tls_socket_server_transport::start() -- run_with_transport()
// used to call listen(dynamic{}, ...) unconditionally, which silently
// discarded on_listen_params()'s cert_file/key_file before this fix (see
// app/wish_cli/server/wish_server_app.cpp).

TEST(ServerTest, TlsTransportRoundTrip) {
  auto srv = start_on_free_port<tls_socket_server_transport>(
      0,
      rmi::auth_module_ptr{},
      rmi::transport::test::tls_server_params(
          rmi::transport::test::kTestServerCert, rmi::transport::test::kTestServerKey));
  const uint16_t kPort = srv.port;

  {
    client c{std::make_unique<tls_socket_client_transport>("127.0.0.1", kPort)};
    c.connect(rmi::transport::test::tls_client_params(rmi::transport::test::kTestCaCert));
    instantiate_template(c, "win", R"({"type":"Window","title":"T"})");
    c.disconnect();
  }

  srv.server->stop();
}

TEST(ServerTest, TlsTransportRejectsUntrustedCa) {
  auto srv = start_on_free_port<tls_socket_server_transport>(
      0,
      rmi::auth_module_ptr{},
      rmi::transport::test::tls_server_params(
          rmi::transport::test::kTestServerCert, rmi::transport::test::kTestServerKey));
  const uint16_t kPort = srv.port;

  {
    // No ca_pem supplied and insecure_skip_verify left false -- the client
    // has no trust anchor for the server's certificate, so the handshake
    // (inside connect()) must fail rather than silently succeeding.
    client c{std::make_unique<tls_socket_client_transport>("127.0.0.1", kPort)};
    EXPECT_THROW(c.connect(), std::runtime_error);
  }

  srv.server->stop();
}

// ── Bind failures ────────────────────────────────────────────────────────────

// A failed listen (here: port already in use) must throw and leave the
// server stopped, not with a render loop still running behind it.
TEST(ServerTest, StartOnPortInUseThrowsAndLeavesServerStopped) {
  auto first = start_on_free_port<socket_server_transport>(0);

  socket_server_transport transport{"127.0.0.1", first.port};
  wish::server srv{transport, std::make_unique<wish::null_renderer>()};
  EXPECT_THROW(srv.start(), std::runtime_error);
  EXPECT_TRUE(srv.should_quit());

  first.server->stop();
}

TEST(ServerTest, StartOnFreePortSkipsAPortAlreadyInUse) {
  auto first = start_on_free_port<socket_server_transport>(0);
  auto second = start_on_free_port<socket_server_transport>(first.port);
  EXPECT_NE(second.port, first.port);

  client c{std::make_unique<socket_client_transport>("127.0.0.1", second.port)};
  EXPECT_NO_THROW(c.connect());
  c.disconnect();

  second.server->stop();
  first.server->stop();
}
