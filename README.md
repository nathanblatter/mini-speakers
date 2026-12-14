# mini-speakers

Turn one or two Mac minis (or any Macs) into a **Bluetooth A2DP Audio Sink speaker** — with **SIP still enabled**, **zero binary patching**, volume sync from your iPhone or Switch, and optional **dual-Mac L/R stereo** over LAN UDP with a **38 ms default output-buffer target**.

It does need `sudo`, an undocumented debug preference, a restart of the system Bluetooth daemon and private-API method swizzling. It has been verified on one macOS version (27.0.1), and a macOS update can break it.

## Status and Limits

- **Work in progress.** There are no automated tests yet.
- **Latency, measured once.** 38 ms is a default target for the output buffer (software buffer plus the hardware latency CoreAudio reports), not an end-to-end latency. AAC sessions start at 80 ms and consoles at 56 ms. From a Mac source over AAC, end-to-end latency measured about 166 ms and the two speakers were 0.22 ms apart (see [Measured latency](#measured-latency)). SBC sources, including consoles, have not been measured yet.
- **Used so far with an iPhone and a Nintendo Switch / Switch 2.** Other sources are untested.
- **Enabling it disables that Mac's own Bluetooth audio output** (to AirPods, headphones, etc.) for as long as it is enabled.

## Measured latency

Measured on 2026-12-13 on the running system, digitally and without a microphone. A MacBook Pro sent 20 clicks per pass over Bluetooth (AAC-LC, 48 kHz). The status endpoints of both daemons (`:8787` and `:8788`) were polled about 1,000 times a second, and the three machines' clocks were aligned with a UDP exchange over the LAN (minimum round trip 0.45–0.83 ms). All figures are medians.

| | Default AAC target (80 ms) | Lowest AAC setting (38 ms asked, 46.7 applied) |
|---|---|---|
| Source to decoded audio on the Bluetooth-facing Mac | 73.6 ms | 70.0 ms |
| LAN hop to the second Mac (encrypted) | 0.53 ms | 0.53 ms |
| Buffer fill, right / left | 90.2 / 89.2 ms (target 71.3) | 62.3 / 62.7 ms (target 38.0) |
| Source to CoreAudio handoff, right | 157.6 ms | 132.8 ms |
| Total with the reported 8.73 ms of hardware latency, right / left | 166.4 / 166.0 ms | 141.5 / 144.6 ms |
| Left speaker minus right speaker | +0.22 ms (SD 0.83) | +1.68 ms |

- Roughly 74 ms passes before decoded audio exists on the sink: the source's encoder, the Bluetooth link and the decode. macOS itself reports 148.67 ms of output latency for this link.
- The buffers sat above their targets, by about 19 ms in the default pass and 24 ms at the lowest setting. The cause is not known yet. At the lowest setting there were two underruns, and the offset between the speakers spiked to 18.6 ms during them.
- The handoff time is the click's arrival plus the buffer fill each daemon reported. The last 8.73 ms is the hardware latency CoreAudio reports, which only a microphone can check.
- One source and one codec. An iPhone, and a console over SBC, have not been measured.

## Features

- **Real Bluetooth Speaker on macOS (SIP intact):** Used so far with an iPhone and a Nintendo Switch / Switch 2; other sources (iPad, Mac, Android, etc.) are untested. Advertises as a standard Bluetooth Loudspeaker (`0x240414`) with **A2DP 1.3 Sink (`0x110B`)** and **AVRCP 1.6 Target (`0x110C`)** records, and implements the subset needed for streaming, volume and now-playing.
- **SBC + AAC-LC (LATM) Decoding & Console Gaming Mode (Nintendo Switch / Switch 2):**
  - Real-time FFmpeg decoding with `SOCK_STREAM` RTP de-coalescing.
  - Detects a Nintendo Switch / Switch 2 by device name on connect and offers it **SBC** only (other sources keep **AAC-LC**), auto-selects `Gaming` EQ, skips AVRCP media polling, and **removes a stale pairing record after a Just Works pairing rejection** (`Code=11`) so the console's retry can pair without manual unpairing.
  - The name list also contains PlayStation / PS5 and USB Bluetooth audio transmitter names (`Creative BT-W*`, `Avantree`, `UGREEN`, `HomeSpot`, `GuliKit`, `Skull`, `FiiO`, `Sennheiser BTD`, or custom `--gaming-match <name>`). That is an untested name-match list: none of those devices has been tried, and any device whose name contains one of the substrings gets the same treatment, including the pairing-record removal.
- **Adaptive Jitter Buffer & Underrun Concealment:**
  - For SBC sessions, tracks the longest gap between Bluetooth media reads in 4-second windows and raises or lowers the latency target on both Macs (28–88 ms; 44–88 ms for consoles), sending `AVDTP_DELAYREPORT` when the source negotiated delay reporting. A retarget fades instead of clicking; raising the target costs a brief gap while the buffer refills.
  - On a local buffer underrun, a pitch-matched (autocorrelation) repeat of the most recent audio with a ~12 ms decay covers up to 30 ms, and playback resumes once 14 ms is buffered. This covers local underruns only: lost LAN packets become silence on the second Mac.
- **Volume Sync & Media Controls (AVRCP 1.6 Target + Controller records):**
  - Your iPhone's volume buttons set the speaker's playback gain (AVRCP absolute volume). Changes made in the Web UI or menu bar are reported back only if the source subscribed to volume notifications. Volume behaviour with the Switch has not been verified.
  - Reads live **Now Playing** track metadata (title, artist, album, progress) from your phone and sends **Play / Pause / Next / Previous** commands back over Bluetooth.
- **Built-in Live Audio Monitor Web UI (`http://127.0.0.1:8787`) & Native macOS Menu Bar App (`mini_speakers_bar`):**
  - Zero-dependency embedded dashboard with a real-time **24-band FFT spectrum analyzer**, **oscilloscope waveform**, **L/R VU & peak dBFS meters**, connected device name, live bitrate/PLL/buffer telemetry, **live Left-speaker heartbeat (online status, LAN RTT, underruns, packet drops; encrypted when a key file is set)**, Now Playing + media transport buttons, live EQ preset switcher (*Mini Boost / Gaming / Warm / Bass Cut / Voice / Flat*), volume slider, and latency target toggle (*25 ms Gaming / 38 ms Switch / 80 ms Smooth AAC*; these are buffer targets, and AAC keeps a 38 ms minimum software buffer, so 25 ms is only reachable with SBC).
  - Native macOS menu bar companions (`./mini_speakers_bar` on the Right Mac, `./left_speaker_bar` on the Left Mac) plus a live terminal CLI (`./speaker-info`, `--watch`, `--json`) and Left-speaker localhost dashboard (`http://127.0.0.1:8788`).
- **Dual-Mac Stereo Pair (38 ms default output-buffer target):**
  - Right channel plays locally via CoreAudio (`AudioUnit`, 128-frame I/O buffer requested, `NSActivityLatencyCritical` activity, `IOPMAssertion` anti-sleep).
  - Left channel streams over LAN UDP (`:4960`, `NET_SERVICE_TYPE_VO` + DSCP EF) to a lightweight companion CoreAudio receiver (`bt_udp_rx`) on a second Mac, with a ping/pong heartbeat for telemetry.
  - Optional built-in **AES-256-CTR + HMAC-SHA256** authenticated encryption with anti-replay protection for audio and control packets and `--allow <ip>` source-IP filtering, using macOS's `CommonCrypto` (zero external dependencies; the per-packet cost has not been benchmarked).
  - The target is each Mac's software buffer plus the hardware latency CoreAudio reports for it (`device + stream + safety + I/O buffer`). Non-console SBC sessions use the `--latency-ms` default of 38 ms; AAC sessions start at 80 ms and consoles at 56 ms. It is not an end-to-end latency: see [Measured latency](#measured-latency).
  - Both Macs run a lock-free SPSC ring buffer with a PI loop on buffer fill: each Mac trims its playback rate by up to 0.2 percent to hold its buffer level. There is no shared clock, and LAN transit time is not compensated.
- **Single-Mac Mode:** Run `./bt_a2dp_sink` without `--peer` to use a single Mac as a stereo Bluetooth speaker immediately.
- **Mac Mini Speaker DSP Engine, No Added Buffering (`Mini Boost` / `Gaming` / `Warm` / `Bass Cut` / `Voice` / `Flat`):**
  - 4-band biquad EQ tuned for Mac mini speakers, **psychoacoustic virtual sub-bass** (38–115 Hz → 120–260 Hz missing-fundamental harmonics), **Mid/Side stereo widening** above 300 Hz, and a stereo-linked dynamic compressor + soft peak limiter. Auto-selects `Gaming` EQ for Switch and `Mini Boost` for phones; toggleable live or disabled with `--no-eq`.
- **Optional Snapcast Fallback (`--snapcast`):** Also supports streaming PCM to Snapcast TCP (`:4953` / `:4954`) or a FIFO (`--fifo`).

## How It Works

macOS normally blocks user-space apps from acting as a Bluetooth A2DP Sink for two reasons:

1. **`bluetoothd` claims L2CAP PSM 25 (`0x0019`) and PSM 23 (`0x0017`) at boot** for macOS's built-in A2DP Source and AVRCP services.
   - As far as the author could determine by reverse engineering (Apple does not document this), `bluetoothd`'s `PlatformConfig::isServiceSupported` reads `a2dp.ServiceSettings` and `avrcp.ServiceSettings` from `com.apple.MobileBluetooth.debug` preferences without requiring an internal Apple build or disabling SIP.
   - `./enable-bt-sink.sh` sets both keys to `false` (with `sudo`) and restarts `bluetoothd`, freeing PSM `0x0019` (AVDTP) and PSM `0x0017` (AVCTP) for user-space SDP + L2CAP registration.
2. **Legacy `IOBluetoothL2CAPChannel` incoming notifications don't fire on modern macOS.**
   - Modern macOS routes Classic L2CAP channels through a `CoreBluetooth` (`CBClassicManager`) shim where incoming channels arrive as XPC message `0x1b` containing `kCBMsgArgSocket` (a raw POSIX `AF_UNIX` `SOCK_STREAM` file descriptor).
   - `bt_a2dp_sink` swizzles `CBClassicManager -handleMsg:args:` inside its own process to take direct ownership of incoming PSM `0x0019` and `0x0017` sockets, then handles AVDTP and AVRCP over them itself: it advertises A2DP 1.3 / AVRCP 1.6 and implements the subset needed for streaming, volume and now-playing.
   - It swizzles a second private method, `IOBluetoothCoreBluetoothCoordinator -pairingAgent:peerDidFailToCompletePairing:error:`, for the pairing recovery above, and makes a few other private IOBluetooth calls (device class, discoverable state, removing a pairing record).

> **Note:** While `enable-bt-sink.sh` is active, that Mac's built-in Bluetooth A2DP *output* (connecting AirPods/headphones *from* that Mac) is disabled because `bluetoothd`'s A2DP Source is turned off. Run `./disable-bt-sink.sh` anytime to restore default macOS Bluetooth behavior in 2 seconds.

## Requirements

- macOS (Apple Silicon / modern macOS with `CoreBluetooth` + `IOBluetooth`; verified on macOS 27.0.1 only)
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

### 1. Free Bluetooth PSM 25 & 23 (one-time, needs `sudo`, persists across reboots)

On the Mac that will accept Bluetooth connections:

```zsh
./enable-bt-sink.sh
```

### 2a. Single-Mac Bluetooth Speaker

```zsh
./bt_a2dp_sink
```

Open Bluetooth settings on your iPhone or Nintendo Switch and connect to your Mac.

### 2b. Dual-Mac Stereo Pair

**(Optional, recommended on shared networks) Generate a shared encryption key** and copy it securely (`chmod 600`) to both Macs:

```zsh
openssl rand -hex 32 > ~/.bt-mini-speakers.key
chmod 600 ~/.bt-mini-speakers.key
scp ~/.bt-mini-speakers.key <LEFT_MAC>:~/.bt-mini-speakers.key
```

**On the Left Mac** (copy `direct_audio.h`, `rx_web_ui.h` + `bt_udp_rx.c` and compile — no Homebrew/FFmpeg needed):

```zsh
clang -O2 -Wall -Wextra -o bt_udp_rx bt_udp_rx.c -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -framework IOKit -lm
./bt_udp_rx --port 4960 --key-file ~/.bt-mini-speakers.key --allow <RIGHT_MAC_LAN_IP>
```

**On the Right Mac** (the Bluetooth sink Mac):

```zsh
./bt_a2dp_sink --peer <LEFT_MAC_LAN_IP> --key-file ~/.bt-mini-speakers.key
```

Both Macs must be given the same key file, or neither: a receiver started without `--key-file` drops every encrypted packet and stays silent, and a receiver with one rejects unencrypted audio. To run without encryption, leave `--key-file` off both commands.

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
| `--key-file <path>` | *(none)* | Encrypt & authenticate UDP packets with AES-256-CTR + HMAC-SHA256 using a shared 32-byte (or 64-hex-char) key file. The receiver must be given the same file. Also reads `BT_UDP_KEY_FILE`. |
| `--latency-ms <ms>` | `38` | Default output-buffer target in ms (software jitter buffer + the hardware latency CoreAudio reports); not a measured end-to-end latency. Applies to SBC sessions from non-console sources (minimum `28`); AAC sessions start at `80` and consoles at `56` whatever this is set to. |
| `--no-eq` | off | Disable the 4-band Mac mini speaker biquad EQ & soft limiter. |
| `--no-stereo-split` | off | Send summed mono to both Macs instead of true Left/Right stereo. |
| `--sbc-only` | off | Advertise SBC only (disables AAC-LC; the effect on latency has not been measured). |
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
| `--key-file <path>` | *(none)* | Require AES-256-CTR + HMAC-SHA256 authenticated packets (rejects unencrypted, tampered, or replayed audio packets). Also reads `BT_UDP_KEY_FILE`. |
| `--allow <ip>` | *(any)* | Only accept UDP packets from this IPv4 address. Also reads `BT_UDP_ALLOW_IP`. |
| `--latency-ms <ms>` | `38` | Initial output-buffer target (replaced by the sender's target, which is carried in every packet header). |
| `--web-port <port>` | `8788` | Port for the Left-speaker localhost status API & live dashboard (`http://127.0.0.1:8788`). |
| `--no-web` | off | Disable the Left-speaker status HTTP server. |

## License

MIT — see [LICENSE](LICENSE).
