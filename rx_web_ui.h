// rx_web_ui.h
// Zero-dependency embedded live status & audio monitor for bt_udp_rx (Left Mac mini).
// Binds strictly to 127.0.0.1:8788 by default; serves GET / and GET /api/state.

#ifndef RX_WEB_UI_H
#define RX_WEB_UI_H

#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define RX_WAVE_N 64

typedef struct {
    pthread_mutex_t mu;
    int      streaming;
    uint32_t stream_id;
    char     sender_ip[64];
    char     allow_ip[64];
    int      udp_port;
    int      encrypted;
    uint64_t start_ms;
    uint64_t last_pkt_ms;
    uint64_t last_ping_ms;

    double   target_ms;
    double   hw_lat_ms;
    uint32_t io_buffer_frames;
    double   buf_fill_ms;
    double   buf_target_ms;
    double   pll_rate;

    uint64_t rx_pkts;
    uint64_t underruns;
    uint64_t overruns;
    uint64_t drops;
    uint64_t rej_ip;
    uint64_t rej_auth;
    uint64_t rej_replay;

    float    vu;
    float    peak;
    float    wave[RX_WAVE_N];
} RxWebState;

typedef struct {
    RxWebState state;
    int        port;
    int        listen_fd;
    int        running;
    pthread_t  thread;
} RxWebServer;

static inline uint64_t rx_web_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static inline void rx_web_push_pcm(RxWebServer *srv, const int16_t *samples, size_t n) {
    if (!srv || !srv->running || !samples || n == 0) return;
    double sumSq = 0.0;
    float pk = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float v = (float)samples[i] * (1.0f / 32768.0f);
        float av = fabsf(v);
        if (av > pk) pk = av;
        sumSq += (double)v * (double)v;
    }
    float rms = (float)sqrt(sumSq / (double)n);

    pthread_mutex_lock(&srv->state.mu);
    srv->state.vu = srv->state.vu * 0.55f + rms * 0.45f;
    srv->state.peak = (pk > srv->state.peak) ? pk : (srv->state.peak * 0.92f);
    for (int i = 0; i < RX_WAVE_N; i++) {
        size_t idx = (size_t)i * n / RX_WAVE_N;
        if (idx >= n) idx = n - 1;
        srv->state.wave[i] = (float)samples[idx] * (1.0f / 32768.0f);
    }
    srv->state.last_pkt_ms = rx_web_now_ms();
    pthread_mutex_unlock(&srv->state.mu);
}

static inline void rx_web_decay_idle(RxWebServer *srv) {
    if (!srv || !srv->running) return;
    uint64_t now = rx_web_now_ms();
    pthread_mutex_lock(&srv->state.mu);
    if (srv->state.last_pkt_ms == 0 || now - srv->state.last_pkt_ms > 350) {
        srv->state.vu *= 0.72f;
        srv->state.peak *= 0.78f;
        if (srv->state.vu < 0.0005f) srv->state.vu = 0.0f;
        if (srv->state.peak < 0.0005f) srv->state.peak = 0.0f;
        for (int i = 0; i < RX_WAVE_N; i++) srv->state.wave[i] *= 0.7f;
    }
    pthread_mutex_unlock(&srv->state.mu);
}

static const char RX_WEB_HTML[] =
"<!doctype html><html lang='en'><head><meta charset='utf-8'/>"
"<meta name='viewport' content='width=device-width,initial-scale=1'/>"
"<title>mini-speakers · Left Speaker</title>"
"<style>"
":root{--bg:#070b14;--card:#0f1629;--border:rgba(148,163,184,.16);--text:#f1f5f9;--muted:#94a3b8;--accent:#38bdf8;--green:#34d399;--amber:#fbbf24;--red:#f87171}"
"*{box-sizing:border-box}body{margin:0;background:radial-gradient(1000px 600px at 15% -10%,rgba(56,189,248,.14),transparent),var(--bg);color:var(--text);font-family:-apple-system,BlinkMacSystemFont,'SF Pro Display',system-ui,sans-serif;min-height:100vh}"
".wrap{max-width:820px;margin:0 auto;padding:24px 20px 36px}"
"header{display:flex;justify-content:space-between;align-items:center;gap:12px;margin-bottom:20px;flex-wrap:wrap}"
".brand{display:flex;align-items:center;gap:12px}"
".dot{width:11px;height:11px;border-radius:50%;background:#475569;transition:.25s}"
".dot.live{background:var(--green);box-shadow:0 0 14px var(--green)}"
".dot.link{background:var(--accent);box-shadow:0 0 10px var(--accent)}"
"h1{margin:0;font-size:20px;font-weight:700;letter-spacing:-.02em}"
".badges{display:flex;gap:8px;flex-wrap:wrap}"
".badge{font-size:12px;font-weight:600;padding:4px 10px;border-radius:999px;background:rgba(30,41,59,.85);border:1px solid var(--border);color:var(--muted)}"
".badge.ok{color:var(--green);border-color:rgba(52,211,153,.35);background:rgba(52,211,153,.09)}"
".badge.hi{color:var(--accent);border-color:rgba(56,189,248,.35);background:rgba(56,189,248,.09)}"
".badge.err{color:var(--red);border-color:rgba(248,113,113,.35);background:rgba(248,113,113,.1)}"
".card{background:var(--card);border:1px solid var(--border);border-radius:16px;padding:18px;margin-bottom:16px;box-shadow:0 12px 32px rgba(0,0,0,.32)}"
"h2{margin:0 0 12px;font-size:12px;font-weight:600;text-transform:uppercase;letter-spacing:.08em;color:var(--muted);display:flex;justify-content:space-between}"
"canvas{width:100%;display:block;border-radius:10px;background:rgba(4,7,15,.65)}"
".vu-row{display:flex;align-items:center;gap:10px;margin-top:12px;font-size:12px;color:var(--muted);font-variant-numeric:tabular-nums}"
".vu-track{flex:1;height:10px;background:rgba(148,163,184,.14);border-radius:999px;overflow:hidden;position:relative}"
".vu-fill{height:100%;width:0%;border-radius:999px;background:linear-gradient(90deg,#38bdf8 0%,#34d399 65%,#fbbf24 88%,#f87171 100%);transition:width 45ms linear}"
".vu-peak{position:absolute;top:0;bottom:0;width:2px;background:#fff;opacity:.85;left:0%}"
".stats{display:grid;grid-template-columns:repeat(4,1fr);gap:10px}"
"@media(max-width:680px){.stats{grid-template-columns:repeat(2,1fr)}}"
".stat{background:rgba(10,15,28,.7);border:1px solid rgba(148,163,184,.1);border-radius:12px;padding:12px}"
".stat .k{font-size:11px;color:var(--muted);text-transform:uppercase;letter-spacing:.06em}"
".stat .v{font-size:17px;font-weight:700;margin-top:4px;font-variant-numeric:tabular-nums}"
".stat .s{font-size:11px;color:var(--muted);margin-top:2px}"
"</style></head><body><div class='wrap'>"
"<header><div class='brand'><div id='dot' class='dot'></div><h1>mini-speakers · Left Speaker</h1></div>"
"<div class='badges'>"
"<span id='b-state' class='badge'>Waiting</span>"
"<span id='b-link' class='badge'>Right Mini</span>"
"<span id='b-crypto' class='badge'>AES-256</span>"
"</div></header>"
"<div class='card'><h2><span>Left Channel Waveform & Level</span><span id='hw-lbl'>48 kHz</span></h2>"
"<canvas id='wave' width='760' height='110'></canvas>"
"<div class='vu-row'><strong>L</strong><div class='vu-track'><div id='vu' class='vu-fill'></div><div id='pk' class='vu-peak'></div></div><span id='db'>-&infin; dB</span></div>"
"</div>"
"<div class='card'><h2><span>Receiver Telemetry</span><span id='up-lbl'>Uptime 0s</span></h2>"
"<div class='stats'>"
"<div class='stat'><div class='k'>Sync Buffer</div><div class='v' id='s-buf'>0.0 / 0.0 ms</div><div class='s' id='s-tgt'>Target 0 ms</div></div>"
"<div class='stat'><div class='k'>PLL Clock</div><div class='v' id='s-pll'>1.00000x</div><div class='s' id='s-ur'>0 underruns</div></div>"
"<div class='stat'><div class='k'>UDP Stream</div><div class='v' id='s-pkts'>0 pkts</div><div class='s' id='s-drops'>0 drops</div></div>"
"<div class='stat'><div class='k'>Security</div><div class='v' id='s-sec'>OK</div><div class='s' id='s-allow'>allow: any</div></div>"
"</div></div></div>"
"<script>"
"const wc=document.getElementById('wave'),wx=wc.getContext('2d');"
"function toDb(v){return v<=0.0002?'-\\u221e dB':(20*Math.log10(v)).toFixed(1)+' dB';}"
"function fmtUp(s){const h=Math.floor(s/3600),m=Math.floor((s%3600)/60),sc=s%60;return h>0?h+'h '+m+'m':(m>0?m+'m '+sc+'s':sc+'s');}"
"function drawWave(w){"
"  const W=wc.width,H=wc.height;wx.clearRect(0,0,W,H);"
"  wx.strokeStyle='rgba(148,163,184,.16)';wx.beginPath();wx.moveTo(0,H/2);wx.lineTo(W,H/2);wx.stroke();"
"  wx.strokeStyle='#38bdf8';wx.lineWidth=2.2;wx.beginPath();"
"  for(let i=0;i<w.length;i++){const x=(i/(w.length-1))*W,y=H/2-(w[i]||0)*(H*0.44);if(i===0)wx.moveTo(x,y);else wx.lineTo(x,y);}wx.stroke();"
"}"
"async function tick(){"
"  try{"
"    const d=await (await fetch('/api/state')).json();"
"    const hbOk=d.last_ping_ago_ms>=0&&d.last_ping_ago_ms<6500;"
"    document.getElementById('dot').className='dot'+(d.streaming?' live':(hbOk?' link':''));"
"    const bs=document.getElementById('b-state');"
"    bs.textContent=d.streaming?('Streaming · #'+d.stream_id):'Idle (Ready)';"
"    bs.className='badge'+(d.streaming?' ok':' hi');"
"    const bl=document.getElementById('b-link');"
"    bl.textContent=hbOk?('Right Mini Linked · '+d.sender_ip):'Right Mini Waiting';"
"    bl.className='badge'+(hbOk?' ok':'');"
"    const bc=document.getElementById('b-crypto');"
"    bc.textContent=d.encrypted?'AES-256-CTR + HMAC':'Unencrypted';"
"    bc.className='badge'+(d.encrypted?' ok':' err');"
"    document.getElementById('hw-lbl').textContent='48 kHz · HW '+d.hw_lat_ms.toFixed(2)+' ms ('+d.io_buffer_frames+'f)';"
"    document.getElementById('up-lbl').textContent='UDP :'+d.udp_port+' · Up '+fmtUp(d.uptime_s);"
"    document.getElementById('vu').style.width=Math.min(100,d.vu*150)+'%';"
"    document.getElementById('pk').style.left=Math.min(99,d.peak*100)+'%';"
"    document.getElementById('db').textContent=toDb(d.peak);"
"    document.getElementById('s-buf').textContent=d.buf_fill_ms.toFixed(1)+' / '+d.buf_target_ms.toFixed(1)+' ms';"
"    document.getElementById('s-tgt').textContent='Target '+d.target_ms.toFixed(0)+' ms (HW '+d.hw_lat_ms.toFixed(1)+' ms)';"
"    document.getElementById('s-pll').textContent=d.pll_rate.toFixed(5)+'x';"
"    document.getElementById('s-ur').textContent=d.underruns+' ur · '+d.overruns+' ov';"
"    document.getElementById('s-pkts').textContent=d.rx_pkts+' pkts';"
"    document.getElementById('s-drops').textContent=d.drops+' drops';"
"    const bad=d.rej_ip+d.rej_auth+d.rej_replay;"
"    document.getElementById('s-sec').textContent=bad===0?'Clean':(bad+' rejected');"
"    document.getElementById('s-allow').textContent='allow: '+(d.allow_ip||'any');"
"    drawWave(d.wave||[]);"
"  }catch(e){}"
"  setTimeout(tick,60);"
"}tick();"
"</script></body></html>";

static void rx_web_send(int cfd, const char *status, const char *ctype, const char *body, size_t len) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        status, ctype, len);
    if (hlen > 0) send(cfd, hdr, (size_t)hlen, 0);
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(cfd, body + off, len - off, 0);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

static void rx_web_build_json(RxWebServer *srv, char *out, size_t cap) {
    RxWebState s;
    pthread_mutex_lock(&srv->state.mu);
    s = srv->state;
    pthread_mutex_unlock(&srv->state.mu);

    uint64_t now = rx_web_now_ms();
    uint64_t up_s = (now > s.start_ms) ? ((now - s.start_ms) / 1000ULL) : 0;
    long long ping_ago = (s.last_ping_ms > 0 && now >= s.last_ping_ms)
                       ? (long long)(now - s.last_ping_ms) : -1LL;

    size_t p = (size_t)snprintf(out, cap,
        "{\"role\":\"left\",\"streaming\":%s,\"stream_id\":%u,"
        "\"sender_ip\":\"%s\",\"allow_ip\":\"%s\",\"udp_port\":%d,"
        "\"encrypted\":%s,\"uptime_s\":%llu,\"last_ping_ago_ms\":%lld,"
        "\"target_ms\":%.1f,\"hw_lat_ms\":%.2f,\"io_buffer_frames\":%u,"
        "\"buf_fill_ms\":%.2f,\"buf_target_ms\":%.2f,\"pll_rate\":%.6f,"
        "\"rx_pkts\":%llu,\"underruns\":%llu,\"overruns\":%llu,\"drops\":%llu,"
        "\"rej_ip\":%llu,\"rej_auth\":%llu,\"rej_replay\":%llu,"
        "\"vu\":%.4f,\"peak\":%.4f,\"wave\":[",
        s.streaming ? "true" : "false", s.stream_id,
        s.sender_ip[0] ? s.sender_ip : (s.allow_ip[0] ? s.allow_ip : ""),
        s.allow_ip, s.udp_port,
        s.encrypted ? "true" : "false",
        (unsigned long long)up_s, ping_ago,
        s.target_ms, s.hw_lat_ms, s.io_buffer_frames,
        s.buf_fill_ms, s.buf_target_ms, s.pll_rate,
        (unsigned long long)s.rx_pkts, (unsigned long long)s.underruns,
        (unsigned long long)s.overruns, (unsigned long long)s.drops,
        (unsigned long long)s.rej_ip, (unsigned long long)s.rej_auth,
        (unsigned long long)s.rej_replay,
        s.vu, s.peak);

    for (int i = 0; i < RX_WAVE_N && p + 16 < cap; i++) {
        p += (size_t)snprintf(out + p, cap - p, "%s%.3f", i ? "," : "", s.wave[i]);
    }
    if (p + 4 < cap) p += (size_t)snprintf(out + p, cap - p, "]}");
}

static void *rx_web_thread_main(void *arg) {
    RxWebServer *srv = (RxWebServer *)arg;
    char req[1024], json[4096];

    while (srv->running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv->listen_fd, &rfds);
        struct timeval tv = { 0, 200000 };
        if (select(srv->listen_fd + 1, &rfds, NULL, NULL, &tv) <= 0) {
            rx_web_decay_idle(srv);
            continue;
        }
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int cfd = accept(srv->listen_fd, (struct sockaddr *)&cli, &clen);
        if (cfd < 0) continue;

        struct timeval rtv = { 1, 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &rtv, sizeof(rtv));

        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n > 0) {
            req[n] = '\0';
            char method[16] = {0}, path[128] = {0};
            if (sscanf(req, "%15s %127s", method, path) == 2 && strcmp(method, "GET") == 0) {
                if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
                    rx_web_send(cfd, "200 OK", "text/html; charset=utf-8", RX_WEB_HTML, sizeof(RX_WEB_HTML) - 1);
                } else if (strcmp(path, "/api/state") == 0) {
                    rx_web_build_json(srv, json, sizeof(json));
                    rx_web_send(cfd, "200 OK", "application/json", json, strlen(json));
                } else {
                    const char *nf = "{\"error\":\"not found\"}";
                    rx_web_send(cfd, "404 Not Found", "application/json", nf, strlen(nf));
                }
            }
        }
        close(cfd);
    }
    return NULL;
}

static int rx_web_start(RxWebServer *srv, int port, int udp_port, int encrypted, const char *allow_ip) {
    memset(srv, 0, sizeof(*srv));
    pthread_mutex_init(&srv->state.mu, NULL);
    srv->port = port;
    srv->listen_fd = -1;
    srv->state.udp_port = udp_port;
    srv->state.encrypted = encrypted;
    srv->state.pll_rate = 1.0;
    srv->state.start_ms = rx_web_now_ms();
    if (allow_ip && allow_ip[0]) {
        strncpy(srv->state.allow_ip, allow_ip, sizeof(srv->state.allow_ip) - 1);
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -2;
    }
    srv->listen_fd = fd;
    srv->running = 1;
    if (pthread_create(&srv->thread, NULL, rx_web_thread_main, srv) != 0) {
        srv->running = 0;
        close(fd);
        srv->listen_fd = -1;
        return -3;
    }
    return 0;
}

static void rx_web_stop(RxWebServer *srv) {
    if (!srv || !srv->running) return;
    srv->running = 0;
    if (srv->listen_fd >= 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
    }
    pthread_join(srv->thread, NULL);
    pthread_mutex_destroy(&srv->state.mu);
}

#endif // RX_WEB_UI_H
