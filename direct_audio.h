// direct_audio.h
// Ultra-low-latency CoreAudio AudioUnit player with lock-free SPSC ring buffer
// and adaptive buffer-fill PI PLL (phase-locks M4 & M6 Mac minis to BT source clock).
// Shared between bt_a2dp_sink (local Right speaker) and bt_udp_rx (remote Left speaker).

#ifndef DIRECT_AUDIO_H
#define DIRECT_AUDIO_H

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIRECT_SAMPLE_RATE  48000
#define DIRECT_RING_FRAMES  32768u
#define DIRECT_RING_MASK    (DIRECT_RING_FRAMES - 1u)

#define BT_UDP_MAGIC        0x42544155u // 'BTAU'
#define BT_UDP_PORT         4960
#define BT_UDP_MAX_FRAMES   320u        // 320 mono S16 frames = 640 B payload (6.67 ms)
#define BT_UDP_FLAG_RESET   0x0001u
#define BT_UDP_FLAG_STOP    0x0002u
#define BT_UDP_FLAG_ENC     0x0004u     // AES-256-CTR payload + 16-byte HMAC-SHA256 tag
#define BT_UDP_TAG_LEN      16u

typedef struct __attribute__((packed)) {
    uint32_t magic;          // htonl(BT_UDP_MAGIC)
    uint32_t stream_id;      // htonl(stream_id)
    uint32_t seq;            // htonl(seq)
    uint16_t num_frames;     // htons(num_frames)
    uint16_t flags;          // htons(flags)
    uint16_t target_ms_x10;  // htons(target_total_ms * 10), e.g. 380 = 38.0 ms
    uint16_t reserved;       // 0
    uint8_t  session_salt[6];// 48-bit (32-bit boot epoch || 16-bit random) nonce prefix
    uint16_t salt_pad;       // 0 (keeps header 28 bytes, 4-byte aligned)
} BtUdpHeader;

// ---------------------------------------------------------------------------
// Authenticated Encryption (AES-256-CTR + HMAC-SHA256 Encrypt-then-MAC)
// Hardware-accelerated via macOS CommonCrypto (~2 us/pkt, zero external deps).
// ---------------------------------------------------------------------------
typedef struct {
    uint8_t enc_key[32];
    uint8_t mac_key[32];
    int     enabled;
} BtUdpCrypto;

static inline int bt_udp_hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline int bt_udp_crypto_load_keyfile(BtUdpCrypto *c, const char *path) {
    memset(c, 0, sizeof(*c));
    if (!path || !path[0]) return 0;

    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t raw[256];
    size_t n = fread(raw, 1, sizeof(raw), f);
    fclose(f);
    if (n < 16) return -2;

    // Trim trailing whitespace if key file is ASCII hex
    size_t trimmed = n;
    while (trimmed > 0 && isspace(raw[trimmed - 1])) trimmed--;

    uint8_t master[64];
    size_t master_len = 0;

    // If trimmed length is >= 64 and all hex chars, decode hex -> binary master key
    int all_hex = (trimmed >= 64 && (trimmed % 2) == 0);
    for (size_t i = 0; all_hex && i < trimmed; i++) {
        if (bt_udp_hex_val(raw[i]) < 0) all_hex = 0;
    }
    if (all_hex) {
        size_t bytes = trimmed / 2;
        if (bytes > sizeof(master)) bytes = sizeof(master);
        for (size_t i = 0; i < bytes; i++) {
            master[i] = (uint8_t)((bt_udp_hex_val(raw[i * 2]) << 4) | bt_udp_hex_val(raw[i * 2 + 1]));
        }
        master_len = bytes;
    } else {
        if (n < 32) return -2;
        master_len = n > sizeof(master) ? sizeof(master) : n;
        memcpy(master, raw, master_len);
    }

    // Domain-separated key derivation via HMAC-SHA256
    const char *enc_label = "bt-mini-speakers-aes256ctr-v1";
    const char *mac_label = "bt-mini-speakers-hmacsha256-v1";
    CCHmac(kCCHmacAlgSHA256, master, master_len, enc_label, strlen(enc_label), c->enc_key);
    CCHmac(kCCHmacAlgSHA256, master, master_len, mac_label, strlen(mac_label), c->mac_key);
    memset(master, 0, sizeof(master));
    memset(raw, 0, sizeof(raw));
    c->enabled = 1;
    return 0;
}

static inline void bt_udp_make_salt(uint8_t salt[6]) {
    uint32_t ts = (uint32_t)time(NULL);
    uint32_t rnd = arc4random();
    salt[0] = (uint8_t)(ts >> 24);
    salt[1] = (uint8_t)(ts >> 16);
    salt[2] = (uint8_t)(ts >> 8);
    salt[3] = (uint8_t)(ts & 0xFF);
    salt[4] = (uint8_t)(rnd >> 8);
    salt[5] = (uint8_t)(rnd & 0xFF);
}

static inline uint32_t bt_udp_salt_ts(const uint8_t salt[6]) {
    return ((uint32_t)salt[0] << 24) | ((uint32_t)salt[1] << 16) |
           ((uint32_t)salt[2] << 8)  | (uint32_t)salt[3];
}

// 96-bit unique nonce (48-bit salt || 16-bit stream_id || 32-bit seq) + 32-bit block counter = 0
static inline void bt_udp_build_iv(const BtUdpHeader *hdr, uint8_t iv[16]) {
    uint32_t sid = ntohl(hdr->stream_id);
    uint32_t seq = ntohl(hdr->seq);
    memcpy(iv, hdr->session_salt, 6);
    iv[6]  = (uint8_t)((sid >> 8) & 0xFF);
    iv[7]  = (uint8_t)(sid & 0xFF);
    iv[8]  = (uint8_t)(seq >> 24);
    iv[9]  = (uint8_t)(seq >> 16);
    iv[10] = (uint8_t)(seq >> 8);
    iv[11] = (uint8_t)(seq & 0xFF);
    iv[12] = 0; iv[13] = 0; iv[14] = 0; iv[15] = 0;
}

static inline int bt_udp_aes256_ctr(const uint8_t key[32], const uint8_t iv[16],
                                    const uint8_t *in, uint8_t *out, size_t len) {
    if (len == 0) return 0;
    CCCryptorRef ref = NULL;
    CCCryptorStatus st = CCCryptorCreateWithMode(
        kCCEncrypt, kCCModeCTR, kCCAlgorithmAES, ccNoPadding,
        iv, key, 32, NULL, 0, 0, kCCModeOptionCTR_BE, &ref);
    if (st != kCCSuccess || !ref) return -1;
    size_t moved = 0;
    st = CCCryptorUpdate(ref, in, len, out, len, &moved);
    CCCryptorRelease(ref);
    return (st == kCCSuccess && moved == len) ? 0 : -2;
}

// Encrypt payload in-place (pkt = [BtUdpHeader][payload][16-byte tag]) and write 16-byte HMAC-SHA256 tag.
// Returns total packet length, or 0 on error.
static inline size_t bt_udp_seal_packet(const BtUdpCrypto *c, uint8_t *pkt, size_t payload_len) {
    BtUdpHeader *hdr = (BtUdpHeader *)pkt;
    uint8_t *payload = pkt + sizeof(BtUdpHeader);
    if (!c || !c->enabled) {
        return sizeof(BtUdpHeader) + payload_len;
    }
    uint8_t iv[16];
    bt_udp_build_iv(hdr, iv);
    if (bt_udp_aes256_ctr(c->enc_key, iv, payload, payload, payload_len) != 0) {
        return 0;
    }
    uint8_t full_tag[CC_SHA256_DIGEST_LENGTH];
    CCHmac(kCCHmacAlgSHA256, c->mac_key, 32, pkt, sizeof(BtUdpHeader) + payload_len, full_tag);
    memcpy(pkt + sizeof(BtUdpHeader) + payload_len, full_tag, BT_UDP_TAG_LEN);
    return sizeof(BtUdpHeader) + payload_len + BT_UDP_TAG_LEN;
}

// Verify 16-byte HMAC-SHA256 tag (constant-time) and decrypt payload in-place.
// Returns 0 on success, negative on authentication/format failure.
static inline int bt_udp_open_packet(const BtUdpCrypto *c, uint8_t *pkt, size_t total_len, size_t payload_len) {
    if (!c || !c->enabled) {
        return (total_len >= sizeof(BtUdpHeader) + payload_len) ? 0 : -1;
    }
    if (total_len < sizeof(BtUdpHeader) + payload_len + BT_UDP_TAG_LEN) {
        return -2;
    }
    const uint8_t *rx_tag = pkt + sizeof(BtUdpHeader) + payload_len;
    uint8_t expected[CC_SHA256_DIGEST_LENGTH];
    CCHmac(kCCHmacAlgSHA256, c->mac_key, 32, pkt, sizeof(BtUdpHeader) + payload_len, expected);
    if (timingsafe_bcmp(rx_tag, expected, BT_UDP_TAG_LEN) != 0) {
        return -3;
    }
    uint8_t iv[16];
    bt_udp_build_iv((const BtUdpHeader *)pkt, iv);
    uint8_t *payload = pkt + sizeof(BtUdpHeader);
    if (bt_udp_aes256_ctr(c->enc_key, iv, payload, payload, payload_len) != 0) {
        return -4;
    }
    return 0;
}

typedef struct {
    int16_t ringL[DIRECT_RING_FRAMES];
    int16_t ringR[DIRECT_RING_FRAMES];
    _Atomic uint64_t write_idx;
    _Atomic uint64_t read_idx;
    _Atomic int      unit_running;
    _Atomic uint64_t last_push_ms;

    // Render-thread-only state (only touched by producer while AudioUnit is stopped)
    double   read_pos;
    double   ewma_fill;
    double   integ;
    double   rate;
    int      playing;
    int      fade_in;
    float    last_sample;
    uint64_t underruns;
    uint64_t overruns;
    uint64_t render_calls;

    // Configuration & measured hardware latency
    double   target_total_ms;
    double   hw_latency_frames;
    double   target_buf_frames;
    double   prefill_frames;
    UInt32   io_buffer_frames;
    UInt32   dev_latency_frames;
    UInt32   stream_latency_frames;
    UInt32   safety_offset_frames;

    AudioUnit au;
    int       initialized;
    const char *label;
} DirectAudioPlayer;

static inline uint64_t direct_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void direct_audio_query_hw_latency(DirectAudioPlayer *p) {
    AudioDeviceID dev = kAudioObjectUnknown;
    UInt32 sz = sizeof(dev);
    AudioObjectPropertyAddress addr = {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, &dev) != noErr ||
        dev == kAudioObjectUnknown) {
        p->hw_latency_frames = 256.0;
        return;
    }

    // Request a low-latency 256-frame (~5.33 ms) hardware I/O buffer size
    UInt32 wantBuf = 256;
    AudioObjectPropertyAddress bufAddr = {
        kAudioDevicePropertyBufferFrameSize,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    sz = sizeof(wantBuf);
    AudioObjectSetPropertyData(dev, &bufAddr, 0, NULL, sz, &wantBuf);

    UInt32 gotBuf = 256;
    sz = sizeof(gotBuf);
    if (AudioObjectGetPropertyData(dev, &bufAddr, 0, NULL, &sz, &gotBuf) == noErr) {
        p->io_buffer_frames = gotBuf;
    } else {
        p->io_buffer_frames = 256;
    }

    UInt32 devLat = 0;
    AudioObjectPropertyAddress latAddr = {
        kAudioDevicePropertyLatency,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    sz = sizeof(devLat);
    if (AudioObjectGetPropertyData(dev, &latAddr, 0, NULL, &sz, &devLat) == noErr) {
        p->dev_latency_frames = devLat;
    }

    UInt32 safety = 0;
    AudioObjectPropertyAddress safeAddr = {
        kAudioDevicePropertySafetyOffset,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    sz = sizeof(safety);
    if (AudioObjectGetPropertyData(dev, &safeAddr, 0, NULL, &sz, &safety) == noErr) {
        p->safety_offset_frames = safety;
    }

    // Query first output stream latency
    UInt32 streamLat = 0;
    AudioObjectPropertyAddress streamsAddr = {
        kAudioDevicePropertyStreams,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    UInt32 streamsSz = 0;
    if (AudioObjectGetPropertyDataSize(dev, &streamsAddr, 0, NULL, &streamsSz) == noErr &&
        streamsSz >= sizeof(AudioStreamID)) {
        AudioStreamID *streams = (AudioStreamID *)malloc(streamsSz);
        if (streams) {
            if (AudioObjectGetPropertyData(dev, &streamsAddr, 0, NULL, &streamsSz, streams) == noErr) {
                AudioObjectPropertyAddress sLatAddr = {
                    kAudioStreamPropertyLatency,
                    kAudioObjectPropertyScopeGlobal,
                    kAudioObjectPropertyElementMain
                };
                sz = sizeof(streamLat);
                AudioObjectGetPropertyData(streams[0], &sLatAddr, 0, NULL, &sz, &streamLat);
            }
            free(streams);
        }
    }
    p->stream_latency_frames = streamLat;

    p->hw_latency_frames = (double)(p->dev_latency_frames + p->stream_latency_frames +
                                    p->safety_offset_frames + p->io_buffer_frames);

    // Compute software ring-buffer target so total acoustic latency matches target_total_ms
    // across different Mac mini generations (M4 vs M6), while keeping a safe floor for AAC bursts.
    double totalFrames = p->target_total_ms * (DIRECT_SAMPLE_RATE / 1000.0);
    double bufFrames = totalFrames - p->hw_latency_frames;
    double minSafe = 672.0; // 14 ms floor
    if (bufFrames < minSafe) bufFrames = minSafe;
    p->target_buf_frames = bufFrames;
    p->prefill_frames = bufFrames;
}

static inline void direct_audio_set_target_ms(DirectAudioPlayer *p, double target_total_ms) {
    if (target_total_ms < 22.0) target_total_ms = 22.0;
    if (target_total_ms > 200.0) target_total_ms = 200.0;
    p->target_total_ms = target_total_ms;
    double totalFrames = p->target_total_ms * (DIRECT_SAMPLE_RATE / 1000.0);
    double bufFrames = totalFrames - p->hw_latency_frames;
    double minSafe = 672.0; // 14 ms floor
    if (bufFrames < minSafe) bufFrames = minSafe;
    p->target_buf_frames = bufFrames;
    p->prefill_frames = bufFrames;
}

static OSStatus direct_audio_render_cb(void *inRefCon,
                                       AudioUnitRenderActionFlags *ioActionFlags,
                                       const AudioTimeStamp *inTimeStamp,
                                       UInt32 inBusNumber,
                                       UInt32 inNumberFrames,
                                       AudioBufferList *ioData) {
    (void)ioActionFlags;
    (void)inTimeStamp;
    (void)inBusNumber;

    DirectAudioPlayer *p = (DirectAudioPlayer *)inRefCon;
    if (!ioData || ioData->mNumberBuffers < 1 || !ioData->mBuffers[0].mData) return noErr;
    float *out = (float *)ioData->mBuffers[0].mData;
    p->render_calls++;

    uint64_t w = atomic_load_explicit(&p->write_idx, memory_order_acquire);
    double avail = (double)w - p->read_pos;

    if (!p->playing) {
        if (avail >= p->prefill_frames) {
            // If we somehow accumulated way more than target before starting, snap to target
            if (avail > p->target_buf_frames + 1440.0) {
                p->read_pos = (double)w - p->target_buf_frames;
                avail = p->target_buf_frames;
            }
            p->playing = 1;
            p->fade_in = 0;
            p->ewma_fill = avail;
            p->integ = 0.0;
            p->rate = 1.0;
        } else {
            memset(out, 0, (size_t)inNumberFrames * 2 * sizeof(float));
            p->last_sample = 0.0f;
            return noErr;
        }
    }

    // Underrun check (need enough samples for max rate 1.003 + interpolation neighbor)
    double need = (double)inNumberFrames * 1.003 + 4.0;
    if (avail < need) {
        p->underruns++;
        p->playing = 0;
        p->read_pos = (double)w;
        atomic_store_explicit(&p->read_idx, w, memory_order_release);
        // Smooth 32-sample ramp from last_sample to 0 to avoid an audible click
        float s = p->last_sample;
        for (UInt32 i = 0; i < inNumberFrames; i++) {
            float v = (i < 32) ? (s * (1.0f - (float)i / 32.0f)) : 0.0f;
            out[i * 2]     = v;
            out[i * 2 + 1] = v;
        }
        p->last_sample = 0.0f;
        return noErr;
    }

    // Overrun protection: if buffer grew > 75 ms above target, snap back cleanly
    if (avail > p->target_buf_frames + 3600.0) {
        p->overruns++;
        p->read_pos = (double)w - p->target_buf_frames;
        p->ewma_fill = p->target_buf_frames;
        p->fade_in = 0;
        avail = p->target_buf_frames;
    }

    // Smooth buffer-fill PI PLL (~1.0s EWMA filters out 21.3ms AAC burst sawtooth completely)
    p->ewma_fill += 0.006 * (avail - p->ewma_fill);
    double err = p->ewma_fill - p->target_buf_frames;
    p->integ += err * 1.5e-8;
    if (p->integ > 0.001)  p->integ = 0.001;
    if (p->integ < -0.001) p->integ = -0.001;

    double rate = 1.0 + err * 1.2e-5 + p->integ;
    if (rate > 1.002) rate = 1.002;
    if (rate < 0.998) rate = 0.998;
    p->rate = rate;

    float last = 0.0f;
    for (UInt32 i = 0; i < inNumberFrames; i++) {
        uint64_t idx0 = (uint64_t)p->read_pos;
        double frac = p->read_pos - (double)idx0;
        uint32_t i0 = (uint32_t)(idx0 & DIRECT_RING_MASK);
        uint32_t i1 = (uint32_t)((idx0 + 1u) & DIRECT_RING_MASK);
        float l0 = (float)p->ringL[i0] * (1.0f / 32768.0f);
        float l1 = (float)p->ringL[i1] * (1.0f / 32768.0f);
        float r0 = (float)p->ringR[i0] * (1.0f / 32768.0f);
        float r1 = (float)p->ringR[i1] * (1.0f / 32768.0f);
        float sL = l0 + (float)frac * (l1 - l0);
        float sR = r0 + (float)frac * (r1 - r0);
        if (p->fade_in < 64) {
            float ramp = (float)p->fade_in / 64.0f;
            sL *= ramp;
            sR *= ramp;
            p->fade_in++;
        }
        out[i * 2]     = sL;
        out[i * 2 + 1] = sR;
        last = 0.5f * (sL + sR);
        p->read_pos += rate;
    }
    p->last_sample = last;
    atomic_store_explicit(&p->read_idx, (uint64_t)p->read_pos, memory_order_release);
    return noErr;
}

static int direct_audio_init(DirectAudioPlayer *p, double target_total_ms, const char *label) {
    memset(p, 0, sizeof(*p));
    p->target_total_ms = target_total_ms > 20.0 ? target_total_ms : 20.0;
    p->label = label ? label : "DirectAudio";
    p->rate = 1.0;

    direct_audio_query_hw_latency(p);

    AudioComponentDescription desc = {
        .componentType = kAudioUnitType_Output,
        .componentSubType = kAudioUnitSubType_DefaultOutput,
        .componentManufacturer = kAudioUnitManufacturer_Apple,
        .componentFlags = 0,
        .componentFlagsMask = 0
    };
    AudioComponent comp = AudioComponentFindNext(NULL, &desc);
    if (!comp) return -1;

    OSStatus st = AudioComponentInstanceNew(comp, &p->au);
    if (st != noErr) return -2;

    AudioStreamBasicDescription asbd;
    memset(&asbd, 0, sizeof(asbd));
    asbd.mSampleRate       = DIRECT_SAMPLE_RATE;
    asbd.mFormatID         = kAudioFormatLinearPCM;
    asbd.mFormatFlags      = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    asbd.mBytesPerPacket   = 8; // 2 ch * float32
    asbd.mFramesPerPacket  = 1;
    asbd.mBytesPerFrame    = 8;
    asbd.mChannelsPerFrame = 2;
    asbd.mBitsPerChannel   = 32;

    st = AudioUnitSetProperty(p->au, kAudioUnitProperty_StreamFormat,
                              kAudioUnitScope_Input, 0, &asbd, sizeof(asbd));
    if (st != noErr) {
        AudioComponentInstanceDispose(p->au);
        p->au = NULL;
        return -3;
    }

    AURenderCallbackStruct cb = { direct_audio_render_cb, p };
    st = AudioUnitSetProperty(p->au, kAudioUnitProperty_SetRenderCallback,
                              kAudioUnitScope_Input, 0, &cb, sizeof(cb));
    if (st != noErr) {
        AudioComponentInstanceDispose(p->au);
        p->au = NULL;
        return -4;
    }

    st = AudioUnitInitialize(p->au);
    if (st != noErr) {
        AudioComponentInstanceDispose(p->au);
        p->au = NULL;
        return -5;
    }

    p->initialized = 1;
    return 0;
}

static void direct_audio_stop(DirectAudioPlayer *p) {
    if (!p->initialized) return;
    if (atomic_load_explicit(&p->unit_running, memory_order_acquire)) {
        AudioOutputUnitStop(p->au);
        atomic_store_explicit(&p->unit_running, 0, memory_order_release);
    }
    p->playing = 0;
    p->read_pos = 0.0;
    p->ewma_fill = p->target_buf_frames;
    p->integ = 0.0;
    p->rate = 1.0;
    p->last_sample = 0.0f;
    atomic_store_explicit(&p->write_idx, 0, memory_order_release);
    atomic_store_explicit(&p->read_idx, 0, memory_order_release);
}

// Stop, clear ring buffer, and pre-start AudioUnit (outputting silence) so both minis are warm
// before the first audio frame arrives!
static void direct_audio_prepare(DirectAudioPlayer *p) {
    if (!p->initialized) return;
    direct_audio_stop(p);
    atomic_store_explicit(&p->last_push_ms, direct_now_ms(), memory_order_release);
    if (AudioOutputUnitStart(p->au) == noErr) {
        atomic_store_explicit(&p->unit_running, 1, memory_order_release);
    }
}

static inline void direct_audio_push_stereo(DirectAudioPlayer *p, const int16_t *left, const int16_t *right, size_t num_frames) {
    if (!p->initialized || num_frames == 0) return;

    if (!atomic_load_explicit(&p->unit_running, memory_order_acquire)) {
        direct_audio_prepare(p);
    }

    uint64_t w = atomic_load_explicit(&p->write_idx, memory_order_relaxed);
    for (size_t i = 0; i < num_frames; i++) {
        uint32_t idx = (uint32_t)((w + i) & DIRECT_RING_MASK);
        p->ringL[idx] = left[i];
        p->ringR[idx] = right[i];
    }
    atomic_store_explicit(&p->write_idx, w + num_frames, memory_order_release);
    atomic_store_explicit(&p->last_push_ms, direct_now_ms(), memory_order_release);
}

static inline void direct_audio_push(DirectAudioPlayer *p, const int16_t *mono_samples, size_t num_frames) {
    direct_audio_push_stereo(p, mono_samples, mono_samples, num_frames);
}

static void direct_audio_check_idle(DirectAudioPlayer *p, uint64_t idle_timeout_ms) {
    if (!p->initialized) return;
    if (!atomic_load_explicit(&p->unit_running, memory_order_acquire)) return;
    uint64_t last = atomic_load_explicit(&p->last_push_ms, memory_order_acquire);
    uint64_t now = direct_now_ms();
    if (now > last && (now - last) >= idle_timeout_ms) {
        direct_audio_stop(p);
    }
}

static void direct_audio_shutdown(DirectAudioPlayer *p) {
    if (!p->initialized) return;
    direct_audio_stop(p);
    AudioUnitUninitialize(p->au);
    AudioComponentInstanceDispose(p->au);
    p->au = NULL;
    p->initialized = 0;
}

#endif // DIRECT_AUDIO_H
