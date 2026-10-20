/**
 * @file src/psp/psp_server.cpp
 * @brief R3D PLAY / PSP: implementação do servidor UDP (fase P1).
 */
#include "psp_server.h"

#include <algorithm>
#include <boost/asio.hpp>
#include <cstdio>
#include <thread>

#include "jpeg_encoder.h"

namespace r3d::psp {
  using boost::asio::ip::udp;
  using clock_t_ = std::chrono::steady_clock;

  namespace {
    struct client_t {
      udp::endpoint addr;
      int w = 480, h = 272, fps = 30, kbps = 1500, quality = 60;
      bool audio = false;
      std::uint16_t app_id = 0;
      std::uint32_t frame_id = 0, aseq = 0;
      input_t input;
      int rtt = 0, loss = 0, psp_fps = 0;
      std::uint32_t psp_last_frame = 0;
      clock_t_::time_point last_rx = clock_t_::now();
    };
  }  // namespace

  struct server_t::impl_t {
    options_t opt;
    boost::asio::io_context io;
    udp::socket sock {io};
    video_source_t source;
    audio_source_t audio_src;
    input_sink_t input_sink;
    session_hook_t session_hook;
    app_list_t app_list;
    app_launch_t app_launch;
    udp::endpoint last_reject_addr;
    int last_reject_code = 0;
    clock_t_::time_point last_reject_time {};
    std::uint32_t audio_pkts = 0;
    std::unique_ptr<client_t> client;
    std::uint32_t seq = 0;
    clock_t_::time_point t0 = clock_t_::now();
    mutable std::mutex mtx;
    status_t st;
    // contadores de 1 s
    std::uint64_t sent_bytes = 0;
    int sent_frames = 0;
    double ms_source = 0, ms_encode = 0;
    int timed = 0;
    clock_t_::time_point t_stat = clock_t_::now();

    void log(const std::string &s) const {
      if (opt.log) {
        opt.log(s);
      }
    }

    void send(type_e t, const std::vector<std::uint8_t> &body, const udp::endpoint &to) {
      auto pkt = header(t, ++seq);
      pkt.insert(pkt.end(), body.begin(), body.end());
      boost::system::error_code ec;
      sock.send_to(boost::asio::buffer(pkt), to, 0, ec);
    }

    void end_client() {
      if (client) {
        if (input_sink) {
          input_sink(input_t {});
        }
        if (session_hook) {
          session_hook(false);
        }
        client.reset();
      }
    }

    void send_applist(const udp::endpoint &to) {
      std::vector<app_entry_t> apps;
      if (app_list) {
        apps = app_list();
      }
      std::vector<std::vector<std::uint8_t>> pages(1);
      std::vector<int> counts(1, 0);
      for (const auto &a : apps) {
        std::string name = a.name.substr(0, 48);
        std::vector<std::uint8_t> ent;
        put32(ent, a.id);
        ent.push_back(0);
        ent.push_back(static_cast<std::uint8_t>(name.size()));
        ent.insert(ent.end(), name.begin(), name.end());
        if (pages.back().size() + ent.size() > 1000 || counts.back() >= 250) {
          pages.emplace_back();
          counts.push_back(0);
        }
        pages.back().insert(pages.back().end(), ent.begin(), ent.end());
        counts.back()++;
      }
      for (std::size_t i = 0; i < pages.size(); i++) {
        std::vector<std::uint8_t> body {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(pages.size()), static_cast<std::uint8_t>(counts[i])};
        body.insert(body.end(), pages[i].begin(), pages[i].end());
        send(APPLIST, body, to);
      }
    }

    bool pin_ok(const hello_t &h) const {
      if (opt.pin == "0000" || opt.pin.size() != 4) {
        return true;
      }
      for (int i = 0; i < 4; i++) {
        if (h.pin[i] != static_cast<std::uint8_t>(opt.pin[i] - '0')) {
          return false;
        }
      }
      return true;
    }

    void on_packet(const std::uint8_t *d, std::size_t n, const udp::endpoint &from) {
      if (n < 8 || get16(d) != MAGIC || d[2] != VERSION) {
        return;
      }
      auto t = static_cast<type_e>(d[3]);
      const std::uint8_t *b = d + 8;
      std::size_t bn = n - 8;

      if (t == APPS) {
        log("lista de apps pedida por " + from.address().to_string());
        send_applist(from);
        return;
      }
      if (t == HELLO) {
        hello_t h {};
        if (!parse_hello(b, bn, h)) {
          return;
        }
        if (!pin_ok(h)) {
          send(REJECT, {1}, from);
          log("HELLO recusado (PIN) de " + from.address().to_string());
          return;
        }
        if (client && client->addr != from && clock_t_::now() - client->last_rx < std::chrono::seconds(5)) {
          send(REJECT, {2}, from);  // ocupado: uma sessão por vez
          return;
        }
        if (!client || client->addr != from) {
          if (last_reject_code && last_reject_addr == from && clock_t_::now() - last_reject_time < std::chrono::seconds(4)) {
            send(REJECT, {static_cast<std::uint8_t>(last_reject_code)}, from);  // HELLO repetido durante uma tentativa lenta: não reabre o app
            return;
          }
          if (h.app_id && app_launch) {  // abre o app pedido (só ids que existem na lista local)
            log("pedido para abrir o app " + std::to_string(h.app_id));
            int code = app_launch(h.app_id);
            if (code != 0) {
              send(REJECT, {static_cast<std::uint8_t>(code)}, from);
              last_reject_addr = from;
              last_reject_code = code;
              last_reject_time = clock_t_::now();
              log("app " + std::to_string(h.app_id) + " recusado (motivo " + std::to_string(code) + ")");
              return;
            }
          }
          end_client();
          client = std::make_unique<client_t>();
          client->addr = from;
          client->w = std::clamp(h.w / 16 * 16, 160, 480);
          client->h = std::clamp(h.h / 16 * 16, 96, 272);
          client->fps = std::clamp<int>(h.fps ? h.fps : 30, 5, 30);
          client->kbps = std::clamp<int>(h.kbps, 300, opt.max_kbps);
          client->audio = (h.flags & 1) && audio_src;  // bit0 do HELLO: o PSP quer áudio
          client->app_id = h.app_id;
          log("cliente " + from.address().to_string() + ":" + std::to_string(from.port()) + " " + std::to_string(client->w) + "x" +
              std::to_string(client->h) + "@" + std::to_string(client->fps) + " " + std::to_string(client->kbps) + "kbps app=" +
              std::to_string(h.app_id));
          if (session_hook) {
            session_hook(true);
          }
        }
        client->last_rx = clock_t_::now();
        std::vector<std::uint8_t> body;
        put16(body, static_cast<std::uint16_t>(client->w));
        put16(body, static_cast<std::uint16_t>(client->h));
        body.push_back(static_cast<std::uint8_t>(client->fps));
        body.push_back(client->audio ? 1 : 0);
        send(ACCEPT, body, from);
        return;
      }
      if (!client || client->addr != from) {
        return;
      }
      client->last_rx = clock_t_::now();
      switch (t) {
        case INPUT:
          if (bn >= 12) {
            client->input.buttons = get32(b);
            client->input.lx = static_cast<std::int8_t>(b[4]);
            client->input.ly = static_cast<std::int8_t>(b[5]);
            if (input_sink) {
              input_sink(client->input);
            }
          }
          break;
        case STATS:
          if (bn >= 10) {
            client->psp_last_frame = get32(b);
            client->psp_fps = get16(b + 4);
            client->loss = get16(b + 6);
            client->rtt = get16(b + 8);
          }
          break;
        case PING:
          if (bn >= 4) {
            send(PONG, std::vector<std::uint8_t>(b, b + 4), from);
          }
          break;
        case BYE:
          log("cliente saiu");
          end_client();
          break;
        default:
          break;
      }
    }

    void send_frame(client_t &c, const std::vector<std::uint8_t> &jpg) {
      std::size_t count = (jpg.size() + CHUNK - 1) / CHUNK;
      auto ts = static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(clock_t_::now() - t0).count());
      for (std::size_t i = 0; i < count; i++) {
        std::size_t off = i * CHUNK, len = std::min(CHUNK, jpg.size() - off);
        std::vector<std::uint8_t> body;
        put32(body, c.frame_id);
        put32(body, ts);
        put16(body, static_cast<std::uint16_t>(i));
        put16(body, static_cast<std::uint16_t>(count));
        put16(body, static_cast<std::uint16_t>(len));
        body.insert(body.end(), jpg.begin() + off, jpg.begin() + off + len);
        send(VIDEO, body, c.addr);
      }
      sent_bytes += jpg.size();
      sent_frames++;
      c.frame_id++;
    }

    void publish_status() {
      std::lock_guard<std::mutex> lk(mtx);
      st.listening = sock.is_open();
      st.client_connected = client != nullptr;
      if (client) {
        st.client_addr = client->addr.address().to_string() + ":" + std::to_string(client->addr.port());
        st.w = client->w;
        st.h = client->h;
        st.fps = client->fps;
        st.kbps_target = client->kbps;
        st.quality = client->quality;
        st.psp_fps = client->psp_fps;
        st.psp_loss_permille = client->loss;
        st.psp_rtt_ms = client->rtt;
        st.buttons = client->input.buttons;
        st.audio = client->audio;
      } else {
        st = status_t {};
        st.listening = sock.is_open();
      }
    }
  };

  server_t::server_t(options_t opt):
      p(std::make_unique<impl_t>()) {
    p->opt = std::move(opt);
  }

  server_t::~server_t() = default;

  void server_t::set_video_source(video_source_t src) {
    p->source = std::move(src);
  }

  void server_t::set_audio_source(audio_source_t src) {
    p->audio_src = std::move(src);
  }

  void server_t::set_input_sink(input_sink_t sink) {
    p->input_sink = std::move(sink);
  }

  void server_t::set_session_hook(session_hook_t hook) {
    p->session_hook = std::move(hook);
  }

  void server_t::set_app_provider(app_list_t list, app_launch_t launch) {
    p->app_list = std::move(list);
    p->app_launch = std::move(launch);
  }

  bool server_t::open() {
    boost::system::error_code ec;
    p->sock.open(udp::v4(), ec);
    if (!ec) {
      p->sock.set_option(boost::asio::socket_base::receive_buffer_size(1 << 20), ec);
      auto addr = boost::asio::ip::make_address_v4(p->opt.bind_address, ec);
      if (!ec) {
        p->sock.bind(udp::endpoint(addr, p->opt.port), ec);
      }
    }
    if (ec) {
      p->log("nao foi possivel abrir UDP " + std::to_string(p->opt.port) + ": " + ec.message());
      boost::system::error_code ignore;
      p->sock.close(ignore);
      return false;
    }
    p->sock.non_blocking(true, ec);
    p->log("servidor PSP ouvindo em UDP " + std::to_string(p->opt.port));
    p->publish_status();
    return true;
  }

  void server_t::run(const std::atomic<bool> &stop) {
    auto &s = *p;
    std::uint8_t buf[2048];
    auto next_frame = clock_t_::now();
    std::vector<std::uint8_t> rgb;
    while (!stop.load()) {
      bool idle = true;
      for (int i = 0; i < 64; i++) {  // drena o que chegou
        udp::endpoint from;
        boost::system::error_code ec;
        std::size_t n = s.sock.receive_from(boost::asio::buffer(buf), from, 0, ec);
        if (ec || n == 0) {
          break;
        }
        idle = false;
        s.on_packet(buf, n, from);
      }
      {  // áudio: envia os blocos prontos (ou descarta se não há cliente com áudio)
        std::uint8_t blk[488];
        for (int i = 0; i < 16 && s.audio_src && s.audio_src(blk); i++) {
          if (s.client && s.client->audio) {
            auto ts = static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(clock_t_::now() - s.t0).count());
            std::vector<std::uint8_t> body;
            put32(body, s.client->aseq++);
            put32(body, ts);
            put16(body, AUDIO_FRAMES);
            put16(body, 0);
            body.insert(body.end(), blk, blk + 488);
            s.send(AUDIO, body, s.client->addr);
            s.audio_pkts++;
            idle = false;
          }
        }
      }
      auto now = clock_t_::now();
      if (s.client && now - s.client->last_rx > std::chrono::seconds(5)) {
        s.log("cliente sem sinal, descartado");
        s.end_client();
      }
      if (s.client && s.source && now >= next_frame) {
        client_t &c = *s.client;
        frame_ctx_t ctx {c.w, c.h, c.fps, c.frame_id, std::chrono::duration<double>(now - s.t0).count(), c.input, c.rtt, c.quality};
        rgb.assign(static_cast<std::size_t>(c.w) * c.h * 3, 0);
        auto ta = clock_t_::now();
        if (s.source(ctx, rgb)) {
          auto tb = clock_t_::now();
          auto jpg = encode_jpeg(rgb.data(), c.w, c.h, c.quality);
          auto tc = clock_t_::now();
          s.ms_source += std::chrono::duration<double, std::milli>(tb - ta).count();
          s.ms_encode += std::chrono::duration<double, std::milli>(tc - tb).count();
          s.timed++;
          double target = c.kbps * 1000.0 / 8 / c.fps;  // bytes por quadro
          if (jpg.size() > target * 1.1) {
            c.quality = std::max(20, c.quality - 4);
          } else if (jpg.size() < target * 0.8) {
            c.quality = std::min(90, c.quality + 2);
          }
          s.send_frame(c, jpg);
        }
        next_frame += std::chrono::microseconds(1000000 / c.fps);
        if (next_frame < now - std::chrono::milliseconds(200)) {
          next_frame = now;
        }
        idle = false;
      } else if (!s.client) {
        next_frame = now;
      }
      if (now - s.t_stat >= std::chrono::seconds(1)) {
        double dt = std::chrono::duration<double>(now - s.t_stat).count();
        if (s.client) {
          char line[260];
          std::snprintf(line, sizeof line, "enviado %4.1f fps %6.0f kbps q=%d (fonte %.1f ms, jpeg %.1f ms) audio %u pct #%u | PSP: %d fps, decodificou #%u, perda %.1f%%, rtt %d ms, botoes 0x%04X",
            s.sent_frames / dt, s.sent_bytes * 8 / dt / 1000, s.client->quality, s.timed ? s.ms_source / s.timed : 0.0, s.timed ? s.ms_encode / s.timed : 0.0,
            s.audio_pkts, s.client->frame_id, s.client->psp_fps, s.client->psp_last_frame, s.client->loss / 10.0, s.client->rtt, s.client->input.buttons);
          s.log(line);
          std::lock_guard<std::mutex> lk(s.mtx);
          s.st.sent_fps = static_cast<int>(s.sent_frames / dt + 0.5);
          s.st.sent_kbps = static_cast<int>(s.sent_bytes * 8 / dt / 1000);
        }
        s.sent_bytes = 0;
        s.audio_pkts = 0;
        s.ms_source = s.ms_encode = 0;
        s.timed = 0;
        s.sent_frames = 0;
        s.t_stat = now;
      }
      s.publish_status();
      if (idle) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    if (s.client) {
      s.send(BYE, {}, s.client->addr);
      s.end_client();
    }
    boost::system::error_code ec;
    s.sock.close(ec);
    s.log("servidor PSP encerrado");
  }

  status_t server_t::status() const {
    std::lock_guard<std::mutex> lk(p->mtx);
    return p->st;
  }
}  // namespace r3d::psp
