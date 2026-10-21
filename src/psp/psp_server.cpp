/**
 * @file src/psp/psp_server.cpp
 * @brief R3D PLAY / PSP: implementação do servidor UDP.
 *
 * Segurança (rede local, sem criptografia):
 *  - o HELLO (com PIN) devolve um ACCEPT com um TOKEN aleatório de 32 bits; todo pacote seguinte do PSP carrega o token, e o servidor
 *    só começa a enviar VIDEO/AUDIO depois do primeiro pacote com o token certo (quem forja o IP de origem não recebe o ACCEPT, logo não
 *    consegue confirmar: não há reflexão de vídeo nem sequestro da sessão por pacotes forjados);
 *  - PIN errado conta falhas por IP (5 em 60 s bloqueiam o IP por 30 s) e há um teto global; HELLO/APPS têm limite de taxa;
 *  - APPS exige o PIN (se configurado) e só responde com no máximo o tamanho do pedido (sem amplificação de reflexão);
 *  - INPUT fora de ordem é descartado e, sem INPUT por 400 ms, o estado de entrada volta ao neutro (sem botões presos).
 */
#include "psp_server.h"

#include <algorithm>
#include <boost/asio.hpp>
#include <cstdio>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
  #include <windows.h>
extern "C" BOOLEAN NTAPI SystemFunction036(PVOID buffer, ULONG length);  // RtlGenRandom (advapi32)
#else
  #include <random>
#endif

#include "jpeg_encoder.h"

namespace r3d::psp {
  using boost::asio::ip::udp;
  using clock_t_ = std::chrono::steady_clock;
  using std::chrono::milliseconds;
  using std::chrono::seconds;

  namespace {
    std::uint32_t random_u32() {
      std::uint32_t v = 0;
#ifdef _WIN32
      if (!SystemFunction036(&v, sizeof v)) {
        v = static_cast<std::uint32_t>(clock_t_::now().time_since_epoch().count());
      }
#else
      std::random_device rd;
      v = rd();
#endif
      return v ? v : 1;
    }

    struct client_t {
      udp::endpoint addr;
      int w = 480, h = 272, fps = 30, kbps = 1500, quality = 60;
      bool audio = false;
      std::uint32_t app_id = 0;
      std::uint32_t frame_id = 0, aseq = 0;
      std::uint32_t token = 0;
      bool confirmed = false;  ///< recebeu um pacote do PSP com o token certo
      bool have_in_seq = false, input_dirty = false;
      std::uint32_t last_in_seq = 0;
      input_t input;
      int rtt = 0, loss = 0, psp_fps = 0;
      std::uint32_t psp_last_frame = 0;
      clock_t_::time_point created = clock_t_::now(), last_rx = clock_t_::now(), last_input = clock_t_::now();
    };

    /// balde de fichas simples (taxa por segundo + rajada)
    struct bucket_t {
      double tokens = 0;
      clock_t_::time_point last {};
      bool take(double rate, double burst, clock_t_::time_point now) {
        if (last == clock_t_::time_point {}) {
          tokens = burst;
        } else {
          tokens = std::min(burst, tokens + std::chrono::duration<double>(now - last).count() * rate);
        }
        last = now;
        if (tokens < 1.0) {
          return false;
        }
        tokens -= 1.0;
        return true;
      }
    };

    struct failure_t {
      int count = 0;
      clock_t_::time_point window_start {}, blocked_until {};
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
    // proteções
    std::unordered_map<std::string, bucket_t> ip_hello, ip_apps;
    bucket_t global_hello;
    std::unordered_map<std::string, failure_t> pin_fail;
    failure_t global_fail;
    std::unordered_map<std::string, clock_t_::time_point> log_last;
    clock_t_::time_point launch_cooldown_until {};

    void log(const std::string &s) const {
      if (opt.log) {
        opt.log(s);
      }
    }

    /// no máximo 1 linha por chave a cada 5 s (pacotes não autenticados não podem inundar o log)
    void log_limited(const std::string &key, const std::string &s) {
      auto now = clock_t_::now();
      auto it = log_last.find(key);
      if (it != log_last.end() && now - it->second < seconds(5)) {
        return;
      }
      if (log_last.size() > 256) {
        log_last.clear();
      }
      log_last[key] = now;
      log(s);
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

    bool rate_ok(std::unordered_map<std::string, bucket_t> &m, const std::string &ip, double rate, double burst) {
      if (m.size() > 512) {
        m.clear();
      }
      return m[ip].take(rate, burst, clock_t_::now());
    }

    bool is_blocked(const std::string &ip) {
      auto now = clock_t_::now();
      if (global_fail.blocked_until > now) {
        return true;
      }
      auto it = pin_fail.find(ip);
      return it != pin_fail.end() && it->second.blocked_until > now;
    }

    void note_pin_failure(const std::string &ip) {
      auto now = clock_t_::now();
      if (pin_fail.size() > 256) {
        pin_fail.clear();
      }
      failure_t &f = pin_fail[ip];
      if (now - f.window_start > seconds(60)) {
        f.window_start = now;
        f.count = 0;
      }
      if (++f.count >= 5) {
        f.blocked_until = now + seconds(30);
        f.count = 0;
        log_limited("block:" + ip, "muitas tentativas de PIN erradas de " + ip + ": bloqueado por 30 s");
      }
      if (now - global_fail.window_start > seconds(60)) {
        global_fail.window_start = now;
        global_fail.count = 0;
      }
      if (++global_fail.count >= 30) {
        global_fail.blocked_until = now + seconds(30);
        global_fail.count = 0;
        log_limited("gblock", "muitas tentativas de PIN erradas (todas as origens): recusando conexoes por 30 s");
      }
    }

    bool pin_required() const {
      return opt.pin.size() == 4 && opt.pin != "0000";
    }

    bool pin_match(const std::uint8_t pin[4]) const {
      if (!pin_required()) {
        return true;
      }
      std::uint8_t diff = 0;  // comparação sem curto-circuito
      for (int i = 0; i < 4; i++) {
        diff |= static_cast<std::uint8_t>(pin[i] ^ static_cast<std::uint8_t>(opt.pin[i] - '0'));
      }
      return diff == 0;
    }

    /// Lista de apps, limitada ao TAMANHO DO PEDIDO (um pedido pequeno forjado não gera tráfego maior para a vítima).
    void send_applist(const udp::endpoint &to, std::size_t budget) {
      std::vector<app_entry_t> apps;
      if (app_list) {
        apps = app_list();
      }
      std::vector<std::vector<std::uint8_t>> pages(1);
      std::vector<int> counts(1, 0);
      std::size_t total = 0;  // bytes já comprometidos nas páginas fechadas (cada uma: 8 de cabeçalho + 3 + corpo)
      bool truncated = false;
      for (const auto &a : apps) {
        std::size_t len = std::min<std::size_t>(a.name.size(), 48);
        if (a.name.size() > len) {
          while (len > 0 && (static_cast<unsigned char>(a.name[len]) & 0xC0) == 0x80) {  // não corta um caractere UTF-8 ao meio
            len--;
          }
        }
        std::vector<std::uint8_t> ent;
        put32(ent, a.id);
        ent.push_back(0);
        ent.push_back(static_cast<std::uint8_t>(len));
        ent.insert(ent.end(), a.name.begin(), a.name.begin() + len);
        if (pages.back().size() + ent.size() > 1000 || counts.back() >= 250) {
          total += 11 + pages.back().size();
          pages.emplace_back();
          counts.push_back(0);
        }
        if (total + 11 + pages.back().size() + ent.size() > budget) {
          truncated = true;
          if (pages.back().empty() && pages.size() > 1) {
            pages.pop_back();
            counts.pop_back();
          }
          break;
        }
        pages.back().insert(pages.back().end(), ent.begin(), ent.end());
        counts.back()++;
      }
      if (truncated) {
        log_limited("applist-trunc", "lista de apps truncada ao tamanho do pedido do PSP");
      }
      for (std::size_t i = 0; i < pages.size(); i++) {
        std::vector<std::uint8_t> body {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(pages.size()), static_cast<std::uint8_t>(counts[i])};
        body.insert(body.end(), pages[i].begin(), pages[i].end());
        send(APPLIST, body, to);
      }
    }

    void on_packet(const std::uint8_t *d, std::size_t n, const udp::endpoint &from) {
      if (n < 8 || get16(d) != MAGIC || d[2] != VERSION) {
        return;
      }
      auto t = static_cast<type_e>(d[3]);
      const std::uint32_t pkt_seq = get32(d + 4);
      const std::uint8_t *b = d + 8;
      std::size_t bn = n - 8;
      const std::string ip = from.address().to_string();
      auto now = clock_t_::now();

      if (t == APPS) {
        // pedido: pin[4] + preenchimento até >= APPS_MIN_REQUEST bytes (o servidor nunca responde mais do que recebeu)
        if (n < APPS_MIN_REQUEST || bn < 4 || is_blocked(ip) || !rate_ok(ip_apps, ip, 2.0, 4.0)) {
          return;
        }
        if (!pin_match(b)) {
          note_pin_failure(ip);
          log_limited("apps-pin:" + ip, "lista de apps recusada (PIN) para " + ip);
          return;
        }
        log_limited("apps:" + ip, "lista de apps pedida por " + ip);
        send_applist(from, n);
        return;
      }
      if (t == HELLO) {
        hello_t h {};
        if (!parse_hello(b, bn, h)) {
          return;
        }
        if (is_blocked(ip) || !global_hello.take(20.0, 40.0, now) || !rate_ok(ip_hello, ip, 5.0, 10.0)) {
          return;  // excesso de tentativas: silêncio (não confirma nem nega nada)
        }
        if (!pin_match(h.pin)) {
          note_pin_failure(ip);
          send(REJECT, {1}, from);
          log_limited("pin:" + ip, "HELLO recusado (PIN) de " + ip);
          return;
        }
        if (client && client->addr != from && now - client->last_rx < seconds(5)) {
          send(REJECT, {2}, from);  // ocupado: uma sessão por vez
          return;
        }
        if (!client || client->addr != from) {
          if (last_reject_code && last_reject_addr == from && now - last_reject_time < seconds(4)) {
            send(REJECT, {static_cast<std::uint8_t>(last_reject_code)}, from);  // HELLO repetido durante uma tentativa lenta: não reabre o app
            return;
          }
          if (h.app_id && app_launch) {  // abre o app pedido (só ids que existem na lista local)
            if (now < launch_cooldown_until) {
              send(REJECT, {5}, from);  // acabou de falhar: espera um pouco antes de tentar de novo
              return;
            }
            log("pedido para abrir o app " + std::to_string(h.app_id));
            int code = app_launch(h.app_id);
            if (code != 0) {
              send(REJECT, {static_cast<std::uint8_t>(code)}, from);
              last_reject_addr = from;
              last_reject_code = code;
              last_reject_time = clock_t_::now();
              if (code == 5) {
                launch_cooldown_until = clock_t_::now() + seconds(3);
              }
              log("app " + std::to_string(h.app_id) + " recusado (motivo " + std::to_string(code) + ")");
              return;
            }
          }
          end_client();
          client = std::make_unique<client_t>();
          client->addr = from;
          client->token = random_u32();
          client->w = std::clamp(h.w / 16 * 16, 160, 480);
          client->h = std::clamp(h.h / 16 * 16, 96, 272);
          client->fps = std::clamp<int>(h.fps ? h.fps : 30, 5, 30);
          client->kbps = std::clamp<int>(h.kbps, 300, opt.max_kbps);
          client->audio = (h.flags & 1) && audio_src;  // bit0 do HELLO: o PSP quer áudio
          client->app_id = h.app_id;
          log("cliente " + ip + ":" + std::to_string(from.port()) + " " + std::to_string(client->w) + "x" + std::to_string(client->h) + "@" + std::to_string(client->fps) + " " +
              std::to_string(client->kbps) + "kbps app=" + std::to_string(h.app_id) + " (aguardando confirmacao)");
          if (session_hook) {
            session_hook(true);
          }
        }
        std::vector<std::uint8_t> body;
        put16(body, static_cast<std::uint16_t>(client->w));
        put16(body, static_cast<std::uint16_t>(client->h));
        body.push_back(static_cast<std::uint8_t>(client->fps));
        body.push_back(client->audio ? 1 : 0);
        put32(body, client->token);
        send(ACCEPT, body, from);
        return;
      }
      if (!client || client->addr != from) {
        return;
      }
      // pacotes da sessão: o token vai no FIM do corpo; sem ele (ou errado) o pacote é descartado em silêncio
      auto token_at = [&](std::size_t off) -> bool {
        return bn >= off + 4 && get32(b + off) == client->token;
      };
      auto confirm = [&]() {
        client->last_rx = now;
        if (!client->confirmed) {
          client->confirmed = true;
          log("PSP confirmado (" + ip + ")");
        }
      };
      switch (t) {
        case INPUT:
          if (token_at(12)) {
            confirm();
            if (client->have_in_seq && static_cast<std::int32_t>(pkt_seq - client->last_in_seq) <= 0) {
              break;  // atrasado/duplicado: não reaplica estado antigo
            }
            client->have_in_seq = true;
            client->last_in_seq = pkt_seq;
            client->input.buttons = get32(b);
            client->input.lx = static_cast<std::int8_t>(b[4]);
            client->input.ly = static_cast<std::int8_t>(b[5]);
            client->last_input = now;
            client->input_dirty = true;
            if (input_sink) {
              input_sink(client->input);
            }
          }
          break;
        case STATS:
          if (token_at(10)) {
            confirm();
            client->psp_last_frame = get32(b);
            client->psp_fps = get16(b + 4);
            client->loss = get16(b + 6);
            client->rtt = get16(b + 8);
          }
          break;
        case PING:
          if (token_at(4)) {
            confirm();
            send(PONG, std::vector<std::uint8_t>(b, b + 4), from);
          }
          break;
        case BYE:
          if (token_at(0)) {
            log("cliente saiu");
            end_client();
          }
          break;
        default:
          break;
      }
    }

    void send_frame(client_t &c, const std::vector<std::uint8_t> &jpg) {
      std::size_t count = (jpg.size() + CHUNK - 1) / CHUNK;
      auto ts = static_cast<std::uint32_t>(std::chrono::duration_cast<milliseconds>(clock_t_::now() - t0).count());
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
      st.client_connected = client != nullptr && client->confirmed;
      if (client && client->confirmed) {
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
      p->log("nao foi possivel abrir UDP " + std::to_string(p->opt.port) + " em " + p->opt.bind_address + ": " + ec.message());
      boost::system::error_code ignore;
      p->sock.close(ignore);
      return false;
    }
    p->sock.non_blocking(true, ec);
    p->log("servidor PSP ouvindo em UDP " + std::to_string(p->opt.port) + " (" + p->opt.bind_address + ")");
    if (!p->pin_required() && p->opt.bind_address != "127.0.0.1") {
      p->log("AVISO: sem PIN (0000): qualquer aparelho da rede pode ver a tela e controlar este PC. Defina psp_pin com 4 numeros diferentes de 0000.");
    }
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
      auto now = clock_t_::now();
      const bool streaming = s.client && s.client->confirmed;
      {  // áudio: envia os blocos prontos (descarta se não há cliente confirmado com áudio)
        std::uint8_t blk[488];
        for (int i = 0; i < 16 && s.audio_src && s.audio_src(blk); i++) {
          if (streaming && s.client->audio) {
            auto ts = static_cast<std::uint32_t>(std::chrono::duration_cast<milliseconds>(clock_t_::now() - s.t0).count());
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
      if (s.client) {
        if (now - s.client->last_rx > seconds(5) || (!s.client->confirmed && now - s.client->created > seconds(3))) {
          s.log(s.client->confirmed ? "cliente sem sinal, descartado" : "cliente nao confirmou o token, descartado");
          s.end_client();
        } else if (s.client->input_dirty && now - s.client->last_input > milliseconds(400)) {
          // o PSP parou de mandar INPUT (travou/sumiu): solta tudo, senão botões e mouse ficariam presos
          s.client->input = input_t {};
          s.client->input_dirty = false;
          if (s.input_sink) {
            s.input_sink(s.client->input);
          }
        }
      }
      if (s.client && s.client->confirmed && s.source && now >= next_frame) {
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
        if (next_frame < now - milliseconds(200)) {
          next_frame = now;
        }
        idle = false;
      } else if (!(s.client && s.client->confirmed)) {
        next_frame = now;
      }
      if (now - s.t_stat >= seconds(1)) {
        double dt = std::chrono::duration<double>(now - s.t_stat).count();
        if (s.client && s.client->confirmed) {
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
        std::this_thread::sleep_for(milliseconds(1));
      }
    }
    if (s.client) {
      std::vector<std::uint8_t> bye;
      put32(bye, s.client->token);
      s.send(BYE, bye, s.client->addr);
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
