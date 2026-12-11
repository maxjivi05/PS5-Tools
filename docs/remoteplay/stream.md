# Remote Play stream protocol (after the Takion handshake)

Protocol notes for the PS5-Tools Remote Play client. Facts were learned by studying PS5Upload's Rust port of chiaki-ng (`third_party/ps5upload/engine/crates/ps5upload-core/src/rp_stream/`); the implementation in `rp/` is written independently from these notes. Multi-byte values are big-endian unless marked LE.

Local crypt = GkCrypt index 2, remote = index 3. The stream starts when STREAMINFO arrives after BANG. Before BANG our MAC fields are zero and key_pos is 0. AV packets arriving before the remote crypt exists are queued (up to 256) and processed once it is ready.

## 1. Takion packets

Packet kind is the low nibble of byte 0.

| Kind | Meaning | MAC offset | key_pos offset |
|---|---|---|---|
| 0x0 | control (SCTP-like chunks) | 0x05 | 0x09 |
| 0x1 | feedback history (to console) | 0x08 | 0x04 |
| 0x2 | video | 0x0a | 0x0e |
| 0x3 | audio / haptics / our mic | 0x0a | 0x0e |
| 0x5 | congestion (to console) | 0x07 | 0x0b |
| 0x6 | feedback state (to console) | 0x08 | 0x04 |

MAC is 4 bytes; key_pos is the low 32 bits.

### Control (kind 0)
Byte 0 = 0x00, then: tag(4: peer tag on send, must equal ours on receive), gmac(4), key_pos(4), chunk type(1: DATA 0x00, INIT 0x01, INIT_ACK 0x02, DATA_ACK 0x03, COOKIE 0x0a, COOKIE_ACK 0x0b), flags(1: DATA 1 = last chunk), length(2) = payload + 4. On receive the bytes after byte 0 must total length + 0x0c.

DATA payload, to console: tsn(4), channel(2), 00 00, then on the first chunk of a message one data-type byte (0x00 protobuf), then message bytes.
DATA payload, from console: tsn(4), channel(2), 2 bytes ignored, data type(1: 0x00 protobuf, 0x07 rumble, 0x09 pad info, 0x0b trigger effects), body. Treat each chunk as a whole message.
DATA_ACK payload: cumulative tsn(4), a_rwnd 0x00019000(4), 4 zero bytes.

Our first TSN = our random tag with bit 0 set, +1 per chunk; the console's first TSN = its tag. Serial-number comparison on 32 bits. Deliver in TSN order, buffering out-of-order chunks; ack every delivered chunk with its TSN; re-ack duplicates with next-1.

Reliability: keep up to 16 unacked DATA chunks, resend identical bytes after 200 ms, give up after 10 sends; DATA_ACK N releases every chunk with TSN <= N. A lost heartbeat that is never resent stalls delivery and the console drops the stream.

Fragmentation: room = MTU - 50 (MTU 1454 on the same /24, 1200 routed). If len + 26 <= room, one chunk with flags 1; else first chunk carries room - 26 bytes, later ones room - 25, only the last has flags 1.

### key_pos and MAC
Before each send take the current counter as key_pos, then advance it by len + (len mod 16). len: DATA = message bytes, DATA_ACK = 29, congestion = 15, feedback = payload + 16, mic = units + 16. Counter stays 0 until the local crypt exists.

Seal: zero MAC field; for control and congestion also zero key_pos while computing; MAC = GkCrypt GMAC(key_pos, whole datagram) = AES-GCM tag over empty plaintext with the packet as AAD, IV = base IV + key_pos/16, truncated to 4 bytes; write MAC, restore key_pos.
Control DATA payloads are not encrypted. AV, feedback and mic payloads are XORed with the AES-CTR keystream at key_pos + 16.
Verify kinds 0, 2, 3, 5 with the remote crypt; rebuild the 64-bit key_pos from the low word with a wrap tracker; drop on MAC mismatch.

### Timers
Heartbeat TakionMessage{type 3} = bytes `08 03` on channel 1 every 1 s. TCP ctrl must keep answering heartbeat request 0x00fe with 0x01fe (8-byte ctrl header, type at bytes 4-5). 15 s without datagrams = dead. Disconnect: TakionMessage{type 8, field 10 = {1: "Client Disconnecting"}} on channel 1, wait up to 1 s for acks or console DISCONNECT, then close ctrl. Use a 4 MiB UDP receive buffer.

## 2. TakionMessage (protobuf), field 1 = type

| Type | Value | Payload field | Contents |
|---|---|---|---|
| BIG | 0x00 | 2 | handshake |
| BANG | 0x01 | 3 | handshake |
| HEARTBEAT | 0x03 | - | |
| CORRUPTFRAME | 0x05 | 6 | {1 start, 2 end} inclusive |
| DISCONNECT | 0x08 | 10 | {1 reason} |
| STREAMINFO | 0x0d | 15 | repeated 1 = {1 width, 2 height, 3 video_header}; 2 = audio_header (14 bytes) |
| STREAMINFOACK | 0x0e | - | |
| CONNECTIONQUALITY | 0x10 | 17 | {1 target bitrate, 2 upstream bitrate, 3 loss f32, 5 rtt f64, 6 loss} |
| CONTROLLERCONNECTION | 0x15 | 22 | {2 connected = 1, 3 type: 2 DualShock 4, 6 DualSense} |
| IDRREQUEST | 0x19 | - | |

Channels: 1 = BIG, heartbeat, controller connection, mic STREAMINFO, disconnect; 9 = STREAMINFOACK; 2 = CORRUPTFRAME and IDRREQUEST.

## 3. AV packets (PS5)

Byte 0: kind in low nibble, bit 4 = nalu_info (3 extra header bytes). Offsets from byte 1:

| Off | Size | Field |
|---|---|---|
| 0x00 | 2 | packet_index |
| 0x02 | 2 | frame_index |
| 0x04 | 4 | dword2 |
| 0x08 | 1 | codec (audio 0x05 = Opus) |
| 0x09 | 4 | GMAC |
| 0x0d | 4 | key_pos |
| 0x11 | 3 video / 1 audio | video: adaptive_stream_index = byte 0x13 >> 5 |
| next | 3 | only if nalu_info, skipped |
| next | 1 | audio only: 0x02 = haptics, else sound |
| rest | | payload, encrypted at key_pos + 16 |

Minimum length after byte 0: 0x18 video, 0x14 audio.
Video dword2: unit_index = (d >> 21) & 0x7ff, units_total = ((d >> 10) & 0x7ff) + 1, units_fec = d & 0x3ff.
Audio dword2: unit_index = (d >> 24) & 0xff, units_total = ((d >> 16) & 0xff) + 1, unit_size = (d >> 8) & 0xff, fec = (d >> 4) & 0xf, source = d & 0xf.

Codec request: ctrl streaming type 1 H.264, 2 HEVC, 3 HEVC HDR; launch spec `videoCodec` avc/hevc, `dynamicRange` SDR/HDR. Each STREAMINFO resolution's video_header is Annex-B parameter sets; feed it to the decoder before the first frame of each adaptive_stream_index; skip packets with no matching resolution. Audio header: channels u8, bits u8, rate BE32, frame_size BE32, 4 ignored; PS5 default 2/16/48000/480.

Video reorder by packet_index: first expected = packet_index - unit_index; drop older; wait up to 16 ms or 64 buffered packets for a gap, then skip ahead.
Frame assembly: m = min(units_fec, total) parity units last, k = total - m source units first. A source unit starts with a BE16 padding count followed by the next slice of the bitstream and is sent without its padding (full size = received + padding); parity units are full size. unit_size comes from the first unit seen. Flush when k units are held, when unit total-1 arrives, or when a newer frame starts. If sources are missing: zero-pad all to unit_size, run FEC, effective size = unit_size - padding (fail if padding >= unit_size). Output = concat of unit[2..effective] for units 0..k-1. Frame index jumps produce Lost{from,to}. Keyframes: H.264 NAL 5, HEVC NAL 16-21.

## 4. FEC

Cauchy Reed-Solomon over GF(2^8), polynomial 0x11d, generator 2 (1/2 = 0x8e). Generator (k+m) x k: identity rows, then parity row i column j = 1 / (i XOR (m + j)). Each byte position is an independent codeword over whole units. Decode when erasures <= m: take the first k surviving rows ascending, invert that k x k matrix (Gauss-Jordan), rebuild missing sources as rows of the inverse times survivors. Audio does not use RS.

## 5. Loss and congestion

For each Lost{from,to} send CORRUPTFRAME on channel 2, plus IDRREQUEST at most every 500 ms.
Congestion packet every 200 ms: 0x05, 00 00, received BE16, lost BE16, GMAC(4), key_pos(4) (key_pos zeroed for the MAC). Video counts units per finished frame; audio counts distinct packets, lost = max(0, (max - min) - received). Cap lost at 5 % of the total. Bitrate adaptation is on the console (`adaptiveStreamMode: "resize"`).

## 6. Audio

Opus (codec 0x05): payload is (source + fec) units of unit_size bytes; discard if sizes disagree. Unit i < source is frame frame_index + i; unit i >= source repeats frame frame_index - fec + (i - source) (skip near stream start when frame_index < 0x8000 and frame_index + (i - source) < fec + 1). Deliver each frame once (64-frame dedupe window).
Haptics (flag 0x02): same framing, units are PCM 3 kHz stereo s16le, 120 bytes per 10 ms; play only newer frames.

## 7. Controller input

Feedback framing: byte 0 = 0x06 state or 0x01 history; seq BE16 (separate counters from 0); count (1, or number of events); key_pos(4); GMAC(4); payload encrypted at key_pos + 16. MAC over the whole packet with only the MAC zeroed.

State payload (0x1c bytes): 0xa0; gyro x,y,z LE16 (rad/s clamped +-30 mapped to 0..0xffff, 0 = 0x7fff); accel x,y,z LE16 (g clamped +-5, idle 0,1,0); orientation LE32 compressed quaternion (idle 0,0,0,1: bit 0 sign of largest component, bits 1-2 its index, then the other three as 9-bit values (clamp(v, +-1/sqrt2) + 1/sqrt2) * 511 / sqrt2); lx, ly, rx, ry BE signed 16 (right/down positive); 0, 0, 1. Send on change and at least every 200 ms.

History events (button value 0xff pressed / 0x00 released):

| Input | Bytes |
|---|---|
| D-pad up/down/left/right | 80 80/81/82/83 value |
| L1 / R1 | 80 84 / 85 value |
| Cross/Circle/Square/Triangle | 80 88/89/8a/8b value |
| L2 / R2 analog | 80 86 / 87 0..ff |
| L3 | 80 af pressed / 8f released |
| R3 | 80 b0 / 90 |
| Options | 80 ac / 8c |
| Create | 80 ad / 8d |
| PS | 80 ae / 8e |
| Touchpad click | 80 b1 / 91 |
| Touch | d0 (down/move) or c0 (up), id & 7f, x >> 4, ((x & f) << 4) \| (y >> 8), y & ff (x 0..1919, y 0..941) |

History rules: newest first; on a new event prepend, keep 16, send all, then keep 8. Within one change: releases, touch, presses, then L2/R2. Resend the last history packet at 20, 50, 100, 200 ms while nothing newer happens. Hold each press (and each release between presses) at least 50 ms.

From the console: rumble (type 0x07) [?, strong, weak]; pad info (0x09) length 0x11 light bar RGB at 1-3, intensity at 12/13, length 0x19 RGB at 9-11, intensity at 20/21; trigger effects (0x0b) [1] left mode, [2] right mode, [5..15] left params, [15..25] right params. To get DualSense haptics/triggers: CONTROLLERCONNECTION type 6, ctrl 0x13 `00 40 00`, ctrl 0x11 `a0 ab 51 bd d1 7e 00 00 ff ff ff ff ff 00 00 00`.

## 8. Mic and keyboard

Mic: ctrl 0x30 `00 00` on first enable; toggle 0x36 `00 01 X 59` (X 0 unmute, 1 mute); uplink STREAMINFO audio header `01 10 0000bb80 000001e0 00000001`. Packet kind 3, 20-byte header: [1..3] packet index, [3..5] frame index = packet + 1, [5..9] `00 02 28 21`, [9] 0x05, [10..14] GMAC, [14..18] key_pos, 0, 0; then three 40-byte Opus units [new][previous][new], encrypted at key_pos + 16.
Keyboard: enable 0x0d `00000001 000005AE 00000000 00000000` then 0x20 `01`; console open 0x21 (length at 0x1c, text from 0x20), change 0x24, closed 0x22; set text 0x23 (counter BE32 from 1, length BE32, zeros, length again at 0x20, text); close 0x25 `00000000` accept / `00000001` cancel.

## 9. Keep-alive checklist

1. After BANG enable both crypts and drain queued AV packets.
2. Store STREAMINFO (resolutions, audio header).
3. Send STREAMINFOACK (channel 9) and CONTROLLERCONNECTION {1, type 2} (channel 1).
4. Ack every console DATA in order, resend ours every 200 ms, answer ctrl heartbeats.
5. Heartbeat every 1 s; congestion every 200 ms; feedback state every <= 200 ms.
6. Verify, decrypt, reorder, assemble with FEC, prefix each stream's video_header.
7. CORRUPTFRAME on loss, IDRREQUEST at most every 500 ms.
8. 15 s silence = dead; DISCONNECT on exit.

Unknown: video codec byte values, video header bytes 0x11-0x12 and nalu_info bytes, some trigger/pad-info bytes, units of CONNECTIONQUALITY, whether the console ever sends multi-chunk DATA, and whether the exact key_pos advance rule is required.
