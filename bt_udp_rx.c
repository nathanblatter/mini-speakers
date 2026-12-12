// bt_udp_rx.c
// Ultra-low-latency CoreAudio UDP receiver for the secondary (Left) Mac speaker.
// Receives 48 kHz S16LE mono PCM packets from bt_a2dp_sink (optionally encrypted
// with AES-256-CTR + HMAC-SHA256 and source-IP filtered) and plays them through
// CoreAudio with adaptive PLL sync (~38 ms total latency).

#include "direct_audio.h"
#include "rx_web_ui.h"

#include <errno.h>
#include <netinet/in.h>
#include <pthread/qos.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static void logf_ts(const char *fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    printf("%02d:%02d:%02d.%03ld ", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000L);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

#define RETIRED_SALT_CAP 64

static int salt_is_retired(const uint8_t retired[RETIRED_SALT_CAP][6], size_t count, const uint8_t salt[6]) {
    for (size_t i = 0; i < count; i++) {
        if (memcmp(retired[i], salt, 6) == 0) return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    int port = BT_UDP_PORT;
    double latency_ms = 38.0;
    const char *key_file = getenv("BT_UDP_KEY_FILE");
    const char *allow_ip = getenv("BT_UDP_ALLOW_IP");
    int web_port = 8788;
    int web_enabled = 1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--latency-ms") == 0 && i + 1 < argc) {
            latency_ms = atof(argv[++i]);
        } else if (strcmp(argv[i], "--key-file") == 0 && i + 1 < argc) {
            key_file = argv[++i];
        } else if (strcmp(argv[i], "--allow") == 0 && i + 1 < argc) {
            allow_ip = argv[++i];
        } else if (strcmp(argv[i], "--web-port") == 0 && i + 1 < argc) {
            web_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-web") == 0) {
            web_enabled = 0;
        }
    }

    BtUdpCrypto crypto;
    memset(&crypto, 0, sizeof(crypto));
    if (key_file && key_file[0]) {
        int krc = bt_udp_crypto_load_keyfile(&crypto, key_file);
        if (krc != 0) {
            fprintf(stderr, "ERROR: Failed to load --key-file '%s' (rc=%d; need >= 32 random bytes or 64 hex chars)\n",
                    key_file, krc);
            return 1;
        }
    }

    int has_allow = 0;
    struct in_addr allow_addr;
    memset(&allow_addr, 0, sizeof(allow_addr));
    if (allow_ip && allow_ip[0]) {
        if (inet_pton(AF_INET, allow_ip, &allow_addr) != 1) {
            fprintf(stderr, "ERROR: Invalid --allow IPv4 address '%s'\n", allow_ip);
            return 1;
        }
        has_allow = 1;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    // Run UDP receive + ring-buffer feed at highest non-realtime macOS QoS
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);

    DirectAudioPlayer player;
    int rc = direct_audio_init(&player, latency_ms, "Left-UDP");
    if (rc != 0) {
        fprintf(stderr, "ERROR: direct_audio_init failed (%d)\n", rc);
        return 1;
    }

    RxWebServer web;
    RxWebServer *webPtr = NULL;
    if (web_enabled && web_port > 0) {
        if (rx_web_start(&web, web_port, port, crypto.enabled, has_allow ? allow_ip : "") == 0) {
            webPtr = &web;
            pthread_mutex_lock(&web.state.mu);
            web.state.target_ms = player.target_total_ms;
            web.state.hw_lat_ms = player.hw_latency_frames * 1000.0 / DIRECT_SAMPLE_RATE;
            web.state.io_buffer_frames = player.io_buffer_frames;
            web.state.buf_target_ms = player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE;
            pthread_mutex_unlock(&web.state.mu);
            logf_ts("Left speaker status UI running at http://127.0.0.1:%d", web_port);
        } else {
            logf_ts("WARNING: Could not bind Left speaker status UI on 127.0.0.1:%d", web_port);
        }
    }

    logf_ts("bt_udp_rx ready on UDP :%d | crypto=%s | allow=%s | target_total=%.1f ms | hw_lat=%.2f ms "
            "(dev=%u stream=%u safe=%u io=%u frames) | target_buf=%.2f ms (%.0f frames)",
            port,
            crypto.enabled ? "AES-256-CTR+HMAC-SHA256" : "OFF",
            has_allow ? allow_ip : "any",
            player.target_total_ms,
            player.hw_latency_frames * 1000.0 / DIRECT_SAMPLE_RATE,
            player.dev_latency_frames, player.stream_latency_frames,
            player.safety_offset_frames, player.io_buffer_frames,
            player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE,
            player.target_buf_frames);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        direct_audio_shutdown(&player);
        return 1;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int rcvbuf = 262144;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    direct_udp_set_realtime_qos(fd);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(fd);
        direct_audio_shutdown(&player);
        return 1;
    }

    uint8_t pkt[sizeof(BtUdpHeader) + BT_UDP_MAX_FRAMES * sizeof(int16_t) + BT_UDP_TAG_LEN + 64];
    uint8_t cur_salt[6] = {0};
    int have_salt = 0;
    uint32_t max_salt_ts = 0;
    uint8_t retired_salts[RETIRED_SALT_CAP][6];
    size_t retired_count = 0;
    size_t retired_next = 0;

    uint32_t cur_stream = 0;
    uint32_t last_seq = 0;
    int have_seq = 0;
    int stream_active = 0;
    uint64_t rx_pkts = 0;
    uint64_t dropped_pkts = 0;
    uint64_t rej_ip = 0;
    uint64_t rej_auth = 0;
    uint64_t rej_replay = 0;
    uint64_t last_stat_ms = direct_now_ms();
    uint64_t last_rej_log_ms = 0;

    while (!g_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { 0, 250000 }; // 250 ms poll for idle stop & signals
        int sr = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (sr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (sr == 0) {
            direct_audio_check_idle(&player, 15000);
            if (webPtr) {
                rx_web_decay_idle(webPtr);
                pthread_mutex_lock(&webPtr->state.mu);
                webPtr->state.streaming = atomic_load_explicit(&player.unit_running, memory_order_acquire) && stream_active;
                webPtr->state.buf_fill_ms = webPtr->state.streaming ? (player.ewma_fill * 1000.0 / DIRECT_SAMPLE_RATE) : 0.0;
                webPtr->state.pll_rate = player.rate;
                webPtr->state.underruns = player.underruns;
                webPtr->state.overruns = player.overruns;
                webPtr->state.drops = dropped_pkts;
                webPtr->state.rej_ip = rej_ip;
                webPtr->state.rej_auth = rej_auth;
                webPtr->state.rej_replay = rej_replay;
                pthread_mutex_unlock(&webPtr->state.mu);
            }
            continue;
        }

        struct sockaddr_in src;
        socklen_t srclen = sizeof(src);
        ssize_t n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&src, &srclen);
        if (n < (ssize_t)sizeof(BtUdpHeader)) continue;

        // 1. Source IP filter (checked before crypto to avoid any CPU work on strangers)
        if (has_allow && src.sin_addr.s_addr != allow_addr.s_addr) {
            rej_ip++;
            uint64_t now = direct_now_ms();
            if (now - last_rej_log_ms >= 5000) {
                last_rej_log_ms = now;
                char ipbuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
                logf_ts("SECURITY: rejected packet from unauthorized IP %s (total ip_rej=%llu)", ipbuf, rej_ip);
            }
            continue;
        }

        BtUdpHeader hdr;
        memcpy(&hdr, pkt, sizeof(hdr));
        if (ntohl(hdr.magic) != BT_UDP_MAGIC) continue;

        uint32_t stream_id     = ntohl(hdr.stream_id);
        uint32_t seq           = ntohl(hdr.seq);
        uint16_t num_frames    = ntohs(hdr.num_frames);
        uint16_t flags         = ntohs(hdr.flags);
        uint16_t target_ms_x10 = ntohs(hdr.target_ms_x10);

        if (num_frames > BT_UDP_MAX_FRAMES) continue;
        size_t payload_len = (size_t)num_frames * sizeof(int16_t);

        // 2. Authenticated encryption check (reject plaintext or forged/tampered packets)
        if (crypto.enabled) {
            if (!(flags & BT_UDP_FLAG_ENC) || bt_udp_open_packet(&crypto, pkt, (size_t)n, payload_len) != 0) {
                rej_auth++;
                uint64_t now = direct_now_ms();
                if (now - last_rej_log_ms >= 5000) {
                    last_rej_log_ms = now;
                    char ipbuf[INET_ADDRSTRLEN] = {0};
                    inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
                    logf_ts("SECURITY: rejected unauthenticated/tampered packet from %s (total auth_rej=%llu)",
                            ipbuf, rej_auth);
                }
                continue;
            }
        } else {
            if ((flags & BT_UDP_FLAG_ENC) || (size_t)n < sizeof(BtUdpHeader) + payload_len) continue;
        }

        // 2b. Authenticated heartbeat PING -> reply immediately with encrypted PONG + live stats
        if (flags & BT_UDP_FLAG_PING) {
            uint8_t pong[sizeof(BtUdpHeader) + sizeof(BtUdpPongPayload) + BT_UDP_TAG_LEN];
            BtUdpHeader phdr;
            memset(&phdr, 0, sizeof(phdr));
            phdr.magic         = htonl(BT_UDP_MAGIC);
            phdr.stream_id     = htonl(0xFFFFu); // distinct nonce domain from audio stream_id
            phdr.seq           = htonl(seq);
            phdr.num_frames    = htons((uint16_t)(sizeof(BtUdpPongPayload) / sizeof(int16_t)));
            phdr.flags         = htons((uint16_t)(BT_UDP_FLAG_PONG | (crypto.enabled ? BT_UDP_FLAG_ENC : 0)));
            phdr.target_ms_x10 = htons((uint16_t)lrint(player.target_total_ms * 10.0));
            memcpy(phdr.session_salt, hdr.session_salt, 6);

            BtUdpPongPayload pl;
            memset(&pl, 0, sizeof(pl));
            pl.underruns     = htonl((uint32_t)player.underruns);
            pl.drops         = htonl((uint32_t)dropped_pkts);
            double fillMs    = stream_active ? (player.ewma_fill * 1000.0 / DIRECT_SAMPLE_RATE) : 0.0;
            double hwMs      = player.hw_latency_frames * 1000.0 / DIRECT_SAMPLE_RATE;
            pl.fill_ms_x10   = htons((uint16_t)lrint(fillMs * 10.0));
            pl.hw_lat_ms_x10 = htons((uint16_t)lrint(hwMs * 10.0));
            pl.streaming     = stream_active ? 1 : 0;

            memcpy(pong, &phdr, sizeof(phdr));
            memcpy(pong + sizeof(phdr), &pl, sizeof(pl));
            size_t pong_len = bt_udp_seal_packet(&crypto, pong, sizeof(pl));
            if (pong_len > 0) {
                sendto(fd, pong, pong_len, 0, (struct sockaddr *)&src, srclen);
            }
            if (webPtr) {
                char ipbuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
                pthread_mutex_lock(&webPtr->state.mu);
                webPtr->state.last_ping_ms = rx_web_now_ms();
                strncpy(webPtr->state.sender_ip, ipbuf, sizeof(webPtr->state.sender_ip) - 1);
                pthread_mutex_unlock(&webPtr->state.mu);
            }
            continue;
        }

        // 3. Anti-replay check across (session_salt, stream_id, seq)
        int same_salt = (have_salt && memcmp(cur_salt, hdr.session_salt, 6) == 0);
        if (same_salt) {
            if (stream_id < cur_stream) {
                rej_replay++;
                continue;
            }
            if (stream_id == cur_stream && have_seq && (int32_t)(seq - last_seq) <= 0) {
                rej_replay++;
                continue;
            }
        } else {
            uint32_t ts = bt_udp_salt_ts(hdr.session_salt);
            if (salt_is_retired(retired_salts, retired_count, hdr.session_salt) ||
                (max_salt_ts > 0 && ts + 5 < max_salt_ts)) {
                rej_replay++;
                uint64_t now = direct_now_ms();
                if (now - last_rej_log_ms >= 5000) {
                    last_rej_log_ms = now;
                    logf_ts("SECURITY: rejected replayed/stale session packet (total replay_rej=%llu)", rej_replay);
                }
                continue;
            }
            // Retiring previous session salt and switching to new sender session
            if (have_salt) {
                memcpy(retired_salts[retired_next], cur_salt, 6);
                retired_next = (retired_next + 1) % RETIRED_SALT_CAP;
                if (retired_count < RETIRED_SALT_CAP) retired_count++;
            }
            memcpy(cur_salt, hdr.session_salt, 6);
            have_salt = 1;
            if (ts > max_salt_ts) max_salt_ts = ts;
            cur_stream = stream_id;
            have_seq = 0;
            stream_active = 0;
        }

        // Handle STOP control packet
        if (flags & BT_UDP_FLAG_STOP) {
            cur_stream = stream_id;
            last_seq = seq;
            have_seq = 1;
            if (stream_active) {
                logf_ts("RX STOP (stream=%u, pkts=%llu, underruns=%llu, overruns=%llu, drops=%llu, rej_ip=%llu, rej_auth=%llu, rej_replay=%llu)",
                        stream_id, rx_pkts, player.underruns, player.overruns, dropped_pkts,
                        rej_ip, rej_auth, rej_replay);
                direct_audio_stop(&player);
                stream_active = 0;
            }
            continue;
        }

        // Live latency update on an already-active stream: snap smoothly without AudioUnit restart
        if ((flags & BT_UDP_FLAG_RESET) && stream_active && stream_id == cur_stream && num_frames == 0) {
            last_seq = seq;
            have_seq = 1;
            if (target_ms_x10 >= 200 && target_ms_x10 <= 2000) {
                direct_audio_set_target_ms_ex(&player, (double)target_ms_x10 / 10.0, 12.0, 1);
                logf_ts("RX LATENCY SNAP stream=%u -> target=%.1f ms (buf=%.1f ms)",
                        stream_id, player.target_total_ms,
                        player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE);
            }
            continue;
        }

        // Start / reset stream on RESET flag or new stream_id
        if ((flags & BT_UDP_FLAG_RESET) || !stream_active || stream_id != cur_stream) {
            cur_stream = stream_id;
            last_seq = seq;
            have_seq = 1;
            stream_active = 1;
            rx_pkts = 0;
            dropped_pkts = 0;
            player.underruns = 0;
            player.overruns = 0;
            if (target_ms_x10 >= 200 && target_ms_x10 <= 2000) {
                direct_audio_set_target_ms(&player, (double)target_ms_x10 / 10.0);
            }
            direct_audio_prepare(&player);
            char ipbuf[INET_ADDRSTRLEN] = {0};
            inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
            logf_ts("RX STREAM START stream=%u from %s (%s, target=%.1f ms, buf=%.1f ms)",
                    stream_id, ipbuf,
                    crypto.enabled ? "encrypted" : "plain",
                    player.target_total_ms,
                    player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE);
            if (num_frames == 0) continue;
        } else {
            if (num_frames == 0) {
                last_seq = seq;
                have_seq = 1;
                continue;
            }
            // Conceal small packet gaps with silence
            uint32_t expected_seq = last_seq + 1;
            int32_t diff = (int32_t)(seq - expected_seq);
            if (diff > 0 && diff <= 4) {
                int16_t zeros[BT_UDP_MAX_FRAMES];
                memset(zeros, 0, sizeof(zeros));
                for (int32_t g = 0; g < diff; g++) {
                    direct_audio_push(&player, zeros, num_frames);
                }
                dropped_pkts += (uint64_t)diff;
            } else if (diff > 4) {
                dropped_pkts += (uint64_t)diff;
            }
            last_seq = seq;
            have_seq = 1;
        }

        const int16_t *samples = (const int16_t *)(pkt + sizeof(BtUdpHeader));
        direct_audio_push(&player, samples, num_frames);
        rx_pkts++;

        if (webPtr) {
            rx_web_push_pcm(webPtr, samples, num_frames);
            if ((rx_pkts & 7u) == 0u || rx_pkts == 1u) {
                char ipbuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
                pthread_mutex_lock(&webPtr->state.mu);
                webPtr->state.streaming = 1;
                webPtr->state.stream_id = cur_stream;
                strncpy(webPtr->state.sender_ip, ipbuf, sizeof(webPtr->state.sender_ip) - 1);
                webPtr->state.target_ms = player.target_total_ms;
                webPtr->state.buf_target_ms = player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE;
                webPtr->state.buf_fill_ms = player.ewma_fill * 1000.0 / DIRECT_SAMPLE_RATE;
                webPtr->state.pll_rate = player.rate;
                webPtr->state.rx_pkts = rx_pkts;
                webPtr->state.underruns = player.underruns;
                webPtr->state.overruns = player.overruns;
                webPtr->state.drops = dropped_pkts;
                webPtr->state.rej_ip = rej_ip;
                webPtr->state.rej_auth = rej_auth;
                webPtr->state.rej_replay = rej_replay;
                pthread_mutex_unlock(&webPtr->state.mu);
            }
        }

        uint64_t now = direct_now_ms();
        if (now - last_stat_ms >= 10000) {
            last_stat_ms = now;
            logf_ts("STATS stream=%u pkts=%llu fill=%.1f/%.1f ms rate=%.6f underruns=%llu drops=%llu",
                    cur_stream, rx_pkts,
                    player.ewma_fill * 1000.0 / DIRECT_SAMPLE_RATE,
                    player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE,
                    player.rate, player.underruns, dropped_pkts);
        }
    }

    logf_ts("Shutting down bt_udp_rx...");
    if (webPtr) rx_web_stop(webPtr);
    close(fd);
    direct_audio_shutdown(&player);
    return 0;
}
