# mini-speakers

Turn one or two Mac minis (or any Macs) into a **native Bluetooth A2DP 1.3 + AVRCP 1.6 Audio Sink speaker** — with **SIP still enabled**, **zero binary patching**, hardware volume sync from your iPhone/Switch/laptop, and optional **~38 ms ultra-low-latency dual-Mac true L/R stereo** over LAN UDP.

## Features

- **Real Bluetooth Speaker on macOS (SIP intact):** Works with iPhone, iPad, Nintendo Switch / Switch 2, Mac, Android, etc. Advertises as a standard Bluetooth Loudspeaker (`0x240414`) with **A2DP 1.3 Sink (`0x110B`)** and **AVRCP 1.6 Target (`0x110C`)**.
- **SBC + AAC-LC (LATM) Decoding & Console Gaming Mode (Nintendo Switch / Switch 2 + PS5):**
  - Real-time FFmpeg decoding with `SOCK_STREAM` RTP de-coalescing.
  - Automatically detects Nintendo Switch / Switch 2, PlayStation / PS5, and popular PS5 USB Bluetooth audio transmitters (`Creative BT-W*`, `Avantree`, `UGREEN`, `HomeSpot`, `GuliKit`, `Skull`, `FiiO`, `Sennheiser BTD`, or custom `--gaming-match <name>`) on L2CAP connect to negotiate **SBC** (eliminating AAC encoder/framing lag while keeping full **AAC-LC** for iPhone/iPad), auto-selects `Gaming` EQ, disables unanswered AVRCP media polling, and **auto-heals stale Just Works pairing rejections** (`Code=11`) so consoles/dongles reconnect cleanly without manual unpairing.
- **Adaptive Jitter Buffer & Predictive Packet Loss Concealment (PLC):**
  - Continuously tracks live Bluetooth RF burst gaps (e.g. Joy-Con 2.4 GHz sharing) and smoothly adjusts sync latency in real time across both Mac minis (`AVDTP_DELAYREPORT` + instant click-free buffer snap).
  - Pitch-matched autocorrelation PLC synthesizes smooth decaying tails during transient RF drops with fast ~14 ms resume instead of audible silence gaps.
- **Hardware Volume Sync & Media Controls (AVRCP 1.6 Target + Controller):**
  - Bidirectional volume sync with your iPhone/Switch hardware volume buttons.
  - Reads live **Now Playing** track metadata (title, artist, album, progress) from your phone and sends **Play / Pause / Next / Previous** commands back over Bluetooth.
- **Built-in Live Audio Monitor Web UI (`http://127.0.0.1:8787`) & Native macOS Menu Bar App (`mini_speakers_bar`):**
  - Zero-dependency embedded dashboard with a real-time **24-band FFT spectrum analyzer**, **oscilloscope waveform**, **L/R VU & peak dBFS meters**, connected device name, live bitrate/PLL/buffer telemetry, **live encrypted Left-speaker heartbeat (online status, LAN RTT, underruns, packet drops)**, Now Playing + media transport buttons, live EQ preset switcher (*Mini Boost / Gaming / Warm / Bass Cut / Voice / Flat*), volume slider, and latency target toggle (*25 ms Gaming / 38 ms Music / 55 ms Safe*).
  - Native macOS menu bar companions (`./mini_speakers_bar` on the Right Mac, `./left_speaker_bar` on the Left Mac) plus a live terminal CLI (`./speaker-info`, `--watch`, `--json`) and Left-speaker localhost dashboard (`http://127.0.0.1:8788`).
- **Dual-Mac Ultra-Low-Latency Stereo Pair (~8.7 ms CoreAudio HW latency):**
  - Right channel plays locally via CoreAudio (`AudioUnit`, 128-frame I/O buffer, `NSActivityLatencyCritical` P-core pinning, `IOPMAssertion` anti-sleep).
  - Left channel streams over LAN UDP (`:4960`, `NET_SERVICE_TYPE_VO` + DSCP EF) to a lightweight companion CoreAudio receiver (`bt_udp_rx`) on a second Mac with bidirectional encrypted heartbeat telemetry.
  - Optional built-in **AES-256-CTR + HMAC-SHA256** authenticated encryption with anti-replay protection and `--allow <ip>` source-IP filtering via macOS's hardware-accelerated `CommonCrypto` (zero external dependencies, ~2 µs/packet).
  - Both Macs measure their own CoreAudio hardware latency (`device + stream + safety + I/O buffer`) and run a lock-free SPSC ring buffer with an adaptive buffer-fill PI PLL to stay phase-locked to the Bluetooth source clock with zero drift.
- **Single-Mac Mode:** Run `./bt_a2dp_sink` without `--peer` to use a single Mac as a stereo Bluetooth speaker immediately.
- **Zero-Latency Mac Mini Speaker DSP Engine (`Mini Boost` / `Gaming` / `Warm` / `Bass Cut` / `Voice` / `Flat`):**
  - 4-band biquad EQ tuned for Mac mini speakers, **psychoacoustic virtual sub-bass** (38–115 Hz → 120–260 Hz missing-fundamental harmonics), **Mid/Side stereo widening** above 300 Hz, and a stereo-linked dynamic compressor + soft peak limiter. Auto-selects `Gaming` EQ for Switch and `Mini Boost` for phones; toggleable live or disabled with `--no-eq`.
- **Optional Snapcast Fallback (`--snapcast`):** Also supports streaming PCM to Snapcast TCP (`:4953` / `:4954`) or a FIFO (`--fifo`).

## How It Works

macOS normally blocks user-space apps from acting as a Bluetooth A2DP Sink for two reasons:

1. **`bluetoothd` claims L2CAP PSM 25 (`0x0019`) and PSM 23 (`0x0017`) at boot** for macOS's built-in A2DP Source and AVRCP services.
   - `bluetoothd`'s `PlatformConfig::isServiceSupported` reads `a2dp.ServiceSettings` and `avrcp.ServiceSettings` from `com.apple.MobileBluetooth.debug` preferences without requiring an internal Apple build or disabling SIP.
   - `./enable-bt-sink.sh` sets both keys to `false` and restarts `bluetoothd`, freeing PSM `0x0019` (AVDTP) and PSM `0x0017` (AVCTP) for user-space SDP + L2CAP registration.
2. **Legacy `IOBluetoothL2CAPChannel` incoming notifications don't fire on modern macOS.**
   - Modern macOS routes Classic L2CAP channels through a `CoreBluetooth` (`CBClassicManager`) shim where incoming channels arrive as XPC message `0x1b` containing `kCBMsgArgSocket` (a raw POSIX `AF_UNIX` `SOCK_STREAM` file descriptor).
   - `bt_a2dp_sink` swizzles `CBClassicManager -handleMsg:args:` inside its own process to take direct ownership of incoming PSM `0x0019` and `0x0017` sockets, then runs a full AVDTP 1.3 + AVRCP 1.6 state machine over them.

> **Note:** While `enable-bt-sink.sh` is active, that Mac's built-in Bluetooth A2DP *output* (connecting AirPods/headphones *from* that Mac) is disabled because `bluetoothd`'s A2DP Source is turned off. Run `./disable-bt-sink.sh` anytime to restore default macOS Bluetooth behavior in 2 seconds.

## Requirements

- macOS (Apple Silicon / modern macOS with `CoreBluetooth` + `IOBluetooth`)
- Xcode Command Line Tools (`xcode-select --install`)
- FFmpeg libraries via Homebrew (only needed on the primary Bluetooth sink Mac; the second Mac running `bt_udp_rx` needs **zero** external dependencies):

```zsh
brew install ffmpeg
```

## Build

```zsh
git clone https://github.com/nathanblatter/mini-speakers.git
cd mini-speakers
make
```

This builds `bt_a2dp_sink`, `bt_udp_rx`, `mini_speakers_bar`, and `left_speaker_bar`.

## Quick Start

### 1. Free Bluetooth PSM 25 & 23 (one-time, persists across reboots)

On the Mac that will accept Bluetooth connections:

```zsh
./enable-bt-sink.sh
```

### 2a. Single-Mac Bluetooth Speaker

```zsh
./bt_a2dp_sink
```

Open Bluetooth settings on your iPhone, Nintendo Switch, or laptop and connect to your Mac.

### 2b. Dual-Mac Synced Stereo Pair (Recommended)

**(Optional, recommended on shared networks) Generate a shared encryption key** and copy it securely (`chmod 600`) to both Macs:

```zsh
openssl rand -hex 32 > ~/.bt-mini-speakers.key
chmod 600 ~/.bt-mini-speakers.key
scp ~/.bt-mini-speakers.key <LEFT_MAC>:~/.bt-mini-speakers.key
```

**On the Left Mac** (copy `direct_audio.h` + `bt_udp_rx.c` and compile — no Homebrew/FFmpeg needed):

```zsh
clang -O2 -Wall -Wextra -o bt_udp_rx bt_udp_rx.c -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -framework IOKit -lm
./bt_udp_rx --port 4960 --key-file ~/.bt-mini-speakers.key --allow <RIGHT_MAC_LAN_IP>
```

**On the Right Mac** (the Bluetooth sink Mac):

```zsh
./bt_a2dp_sink --peer <LEFT_MAC_LAN_IP> --key-file ~/.bt-mini-speakers.key
```

You can also configure these via environment variables (`BT_UDP_PEER`, `BT_UDP_KEY_FILE`, `BT_UDP_ALLOW_IP`).

### Revert macOS Bluetooth Back to Normal

```zsh
./disable-bt-sink.sh
```

## CLI Options

### `bt_a2dp_sink`

| Flag | Default | Description |
| --- | --- | --- |
| `--peer <host>[:port]` | *(none)* | Stream Left channel via UDP to a second Mac running `bt_udp_rx` (default port `4960`). Also reads `BT_UDP_PEER`. |
| `--key-file <path>` | *(none)* | Encrypt & authenticate UDP packets with AES-256-CTR + HMAC-SHA256 using a shared 32-byte (or 64-hex-char) key file. Also reads `BT_UDP_KEY_FILE`. |
| `--latency-ms <ms>` | `38` | Target total acoustic latency in ms (software jitter buffer + measured CoreAudio hardware latency). Try `25`–`30` for Switch gaming on wired Ethernet. |
| `--no-eq` | off | Disable the 4-band Mac mini speaker biquad EQ & soft limiter. |
| `--no-stereo-split` | off | Send summed mono to both Macs instead of true Left/Right stereo. |
| `--sbc-only` | off | Advertise SBC only (disables AAC-LC; can slightly reduce source encoding latency on some devices). |
| `--gaming-match <str>` | *(built-in list)* | Add an extra case-insensitive device-name substring to trigger console gaming mode (SBC + Gaming EQ + adaptive jitter). May be repeated. |
| `--name <name>` | `Mac mini Speakers` | SDP Bluetooth service name. |
| `--no-discoverable` | off | Do not automatically turn Bluetooth discoverable mode on. |
| `--web-port <port>` | `8787` | Port for the built-in Live Audio Monitor Web UI (`http://127.0.0.1:8787`). |
| `--web-bind <ip>` | `127.0.0.1` | Bind address for the Web UI (localhost-only by default for security). |
| `--no-web` | off | Disable the built-in Web UI server. |
| `--snapcast` | off | Use legacy Snapcast TCP output (`127.0.0.1:4953` / `4954`) instead of direct CoreAudio + UDP. |
| `--fifo <path>` | *(none)* | Write decoded 48 kHz S16LE stereo PCM to a named pipe or file. |

### `bt_udp_rx`

| Flag | Default | Description |
| --- | --- | --- |
| `--port <port>` | `4960` | UDP listen port for incoming Left-channel PCM packets. |
| `--key-file <path>` | *(none)* | Require AES-256-CTR + HMAC-SHA256 authenticated packets (rejects unencrypted, tampered, or replayed packets). Also reads `BT_UDP_KEY_FILE`. |
| `--allow <ip>` | *(any)* | Only accept UDP packets from this IPv4 address. Also reads `BT_UDP_ALLOW_IP`. |
| `--latency-ms <ms>` | `38` | Initial target acoustic latency (automatically synced from the sender's stream header). |
| `--web-port <port>` | `8788` | Port for the Left-speaker localhost status API & live dashboard (`http://127.0.0.1:8788`). |
| `--no-web` | off | Disable the Left-speaker status HTTP server. |

## License

MIT — see [LICENSE](LICENSE).
