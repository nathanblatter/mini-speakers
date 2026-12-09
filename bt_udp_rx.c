// bt_udp_rx.c
// Ultra-low-latency CoreAudio UDP receiver for the secondary (Left) Mac speaker.
// Receives 48 kHz S16LE mono PCM packets from bt_a2dp_sink and plays them
// through CoreAudio with adaptive PLL sync (~25-35 ms total latency).

#include "direct_audio.h"

#include <errno.h>
#include <netinet/in.h>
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

int main(int argc, char **argv) {
    int port = BT_UDP_PORT;
    double latency_ms = 38.0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--latency-ms") == 0 && i + 1 < argc) {
            latency_ms = atof(argv[++i]);
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    DirectAudioPlayer player;
    int rc = direct_audio_init(&player, latency_ms, "Left-UDP");
    if (rc != 0) {
        fprintf(stderr, "ERROR: direct_audio_init failed (%d)\n", rc);
        return 1;
    }

    logf_ts("bt_udp_rx ready on UDP :%d | target_total=%.1f ms | hw_lat=%.2f ms "
            "(dev=%u stream=%u safe=%u io=%u frames) | target_buf=%.2f ms (%.0f frames)",
            port, player.target_total_ms,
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

    uint8_t pkt[sizeof(BtUdpHeader) + BT_UDP_MAX_FRAMES * sizeof(int16_t) + 64];
    uint32_t cur_stream = 0;
    uint32_t expected_seq = 0;
    int have_stream = 0;
    uint64_t rx_pkts = 0;
    uint64_t dropped_pkts = 0;
    uint64_t last_stat_ms = direct_now_ms();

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
            continue;
        }

        struct sockaddr_in src;
        socklen_t srclen = sizeof(src);
        ssize_t n = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&src, &srclen);
        if (n < (ssize_t)sizeof(BtUdpHeader)) continue;

        BtUdpHeader hdr;
        memcpy(&hdr, pkt, sizeof(hdr));
        if (ntohl(hdr.magic) != BT_UDP_MAGIC) continue;

        uint32_t stream_id     = ntohl(hdr.stream_id);
        uint32_t seq           = ntohl(hdr.seq);
        uint16_t num_frames    = ntohs(hdr.num_frames);
        uint16_t flags         = ntohs(hdr.flags);
        uint16_t target_ms_x10 = ntohs(hdr.target_ms_x10);

        if (flags & BT_UDP_FLAG_STOP) {
            logf_ts("RX STOP (stream=%u, pkts=%llu, underruns=%llu, overruns=%llu, drops=%llu)",
                    stream_id, rx_pkts, player.underruns, player.overruns, dropped_pkts);
            direct_audio_stop(&player);
            have_stream = 0;
            continue;
        }

        if ((flags & BT_UDP_FLAG_RESET) || !have_stream || stream_id != cur_stream) {
            cur_stream = stream_id;
            expected_seq = seq;
            have_stream = 1;
            rx_pkts = 0;
            dropped_pkts = 0;
            player.underruns = 0;
            player.overruns = 0;
            if (target_ms_x10 >= 220 && target_ms_x10 <= 2000) {
                direct_audio_set_target_ms(&player, (double)target_ms_x10 / 10.0);
            }
            direct_audio_prepare(&player);
            char ipbuf[INET_ADDRSTRLEN] = {0};
            inet_ntop(AF_INET, &src.sin_addr, ipbuf, sizeof(ipbuf));
            logf_ts("RX STREAM START stream=%u from %s (target=%.1f ms, buf=%.1f ms, AudioUnit warm)",
                    stream_id, ipbuf, player.target_total_ms,
                    player.target_buf_frames * 1000.0 / DIRECT_SAMPLE_RATE);
        }

        if (num_frames == 0) {
            expected_seq = seq + 1;
            continue;
        }
        if (num_frames > BT_UDP_MAX_FRAMES) continue;
        if ((size_t)n < sizeof(BtUdpHeader) + (size_t)num_frames * sizeof(int16_t)) continue;

        // Ignore wildly out-of-order stale packets, conceal small gaps with silence
        int32_t diff = (int32_t)(seq - expected_seq);
        if (diff < 0) continue;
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
        expected_seq = seq + 1;

        const int16_t *samples = (const int16_t *)(pkt + sizeof(BtUdpHeader));
        direct_audio_push(&player, samples, num_frames);
        rx_pkts++;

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
    close(fd);
    direct_audio_shutdown(&player);
    return 0;
}
