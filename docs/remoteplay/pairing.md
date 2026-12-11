# Remote Play discovery, pairing and session start

Protocol notes for the PS5-Tools Remote Play client, learned by studying PS5Upload (`third_party/ps5upload/engine/crates/ps5upload-core/src/rp_regist.rs`, `rp_session.rs`, `rp_stream/`, and `payload/src/remoteplay.c`). The client in `rp/` is written independently from these notes. Big-endian unless noted; HMAC = HMAC-SHA256.

## Ports and order

| Port | Transport | Use |
|---|---|---|
| 9302 | UDP | discovery and wake |
| 9295 | UDP | registration pre-search `SRC3`/`RES3` |
| 9295 | TCP | registration, session init, ctrl |
| 9296 | UDP | Takion stream |
| 9297 | UDP | Senkusha probe (skipped: MTU 1454, RTT 1 ms) |

Order: search, wake if 620, pair once; per session: init (nonce), ctrl (auth, SESSION_ID, heartbeats), Takion INIT/COOKIE, BIG/BANG, crypt on, STREAMINFO, stream.

## 1. Discovery and wake (UDP 9302)

Version `00030010`. Search: `SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n` + 0x00, unicast and subnet broadcast, twice 500 ms apart. Reply: `HTTP/1.1 <code> <text>` then `key:value` LF lines (strip trailing NULs). 200 = awake, 620 = standby. Keys: host-id (MAC, 12 hex), host-type, host-name, host-request-port, system-version, running-app-name, running-app-titleid.
Wake: `WAKEUP * HTTP/1.1\nclient-type:vr\nauth-type:R\nmodel:w\napp-type:r\nuser-credential:<N>\ndevice-discovery-protocol-version:00030010\n` + 0x00 (NUL required, never acked). N = decimal of the wake credential (below). Wake needs Remote Play, "Stay Connected to the Internet" and "Enable Turning On PS5 from Network".

## 2. Registration (TCP 9295)

Inputs: account id = base64 of the 8-byte PSN account id (registry bytes, little-endian as a number); PIN = 8 digits as u32.

Pre-search (required): UDP `SRC3` to 9295 (bind local 9295 if possible), expect `RES3` within 5 s.

Constants: HMAC key `46 46 87 b3 49 ca 8c e8 59 c5 27 0f 5d 7a 69 d6`; Client-Type `dabfa2ec873de5839bee8d3f4c0239c4282c07c25c6077a2931afcf0adc0d34f`; tables INIT_KEY (512 B, SHA-256 53b11608360076562655967ca89d6bd5e9b8c05220644075bb49876c95cd3965) and AERO_KEY (512 B, SHA-256 3299d292a30e9be23c16a79bdd1a7cf8862a973ead751fd20d6d7c48154edeb0).

Body:
1. nonce = 16 random bytes; padding = 480 bytes of 0x41.
2. init_off = padding[0x18d] & 0x1f (1); aero_off = padding[0] >> 3 (8).
3. aero[i] = ((nonce[i] ^ AERO_KEY[i*0x20 + aero_off]) + 0xd3 + i) & 0xff.
4. padding[0xc7..0xcf] = aero[8..16]; padding[0x191..0x199] = aero[0..8].
5. seed[i] = INIT_KEY[(i*0x20 + init_off) % 512]; XOR the PIN big-endian into seed[0xc..0xf].
6. IV = first 16 bytes of HMAC(HMAC key, nonce || 0 as BE64).
7. ciphertext = AES-128-CFB128(seed, IV, "Client-Type: <ct>\r\nNp-AccountId: <b64>\r\n").
8. body = padding || ciphertext.

Test vectors: seed(pin 78703893, off 0x1e) = e29d644c141b9d617431a56d34cfc17f; IV(nonce 3e7e7a825973adab2f694346bd44dab5, ctr 0) = 9044408273f8044dca767b5a16394d64.

Request (CRLF): `POST /sie/ps5/rp/sess/rgst HTTP/1.1`, `HOST: 10.0.2.15`, `User-Agent: remoteplay Windows`, `Connection: close`, `Content-Length: <n>`, `RP-Version: 1.0`, blank line, body. Keep writing side open and read to EOF.

Response: status >= 300 gives `RP-Application-Reason`: 80108b09 wrong PIN, 80108b03 not ready, 80108b02 account rejected, 80108b10 in use, 80108b15 crashed, 80108b11 version mismatch. On 200 decrypt the body with a fresh AES-CFB(seed, IV); keep `PS5-RegistKey` (hex of ASCII), `RP-Key` (32 hex = 16 B morning key), `PS5-Mac`, `PS5-Nickname`. Store both keys right-padded with '0' to 32 hex and decoded to 16 bytes.
Wake credential: regist key bytes up to the first 0x00, read as ASCII hex text, parsed as a number, sent in decimal.

## 3. Session (TCP 9295)

Init: `GET /sie/ps5/rp/sess/init HTTP/1.1`, `Host: <host>:9295`, `User-Agent: remoteplay Windows`, `Connection: close`, `Content-Length: 0`, `RP-Registkey: <lower hex of regist key up to first 0x00>`, `Rp-Version: 1.0`. Do not half-close. 200 gives `RP-Nonce` (base64, 16 B). Request the nonce once per attempt; retry only ctrl (a second init returns 80108b10).

Ctrl keys (tables AUTH_NONCE_KEY 3584 B SHA-256 1db53dc52e9259b87d3b4e6c93ed008eb3aeed3a05d8dbeb27ce12c92511beb9, AUTH_SEED_KEY 3584 B SHA-256 22f6776ae81cc9bf2e562abee4618e3a32557875af5cd346145a5f2a5d81009b):
- ambassador[i] = ((nonce[i] - 0x2d - i) & 0xff) ^ NONCE_KEY[(nonce[0] >> 3) * 0x70 + i]
- bright[i] = ((rpkey[i] + 0x18 + i) & 0xff) ^ nonce[i] ^ SEED_KEY[(nonce[7] >> 3) * 0x70 + i]
- IV(c) = first 16 B of HMAC(HMAC key, ambassador || c as BE64)
- each item = fresh AES-128-CFB128(bright, IV(c)); separate send and receive counters.

Ctrl request, items on counters 0..4, base64: RP-Auth = 16-byte regist key; RP-Did = `00 18 00 00 00 07 00 40 00 80` + 16 stable client-id bytes + 6 zero bytes; RP-OSType = `Win10.0.0\0`; RP-StartBitrate = 4 zero bytes; RP-StreamingType = LE32 1 H.264 / 2 HEVC / 3 HEVC HDR.
`GET /sie/ps5/rp/sess/ctrl HTTP/1.1`, Host, User-Agent, `Connection: keep-alive`, `Content-Length: 0`, RP-Auth, `RP-Version: 1.0`, RP-Did, `RP-ControllerType: 3`, `RP-ClientType: 11`, RP-OSType, `RP-ConPath: 1`, RP-StartBitrate, RP-StreamingType. 200 = accepted; 403 = wrong RP-Key; 80108bff or reset = still booting, retry ctrl (8 x 1 s).

Ctrl framing after the HTTP head: `[BE32 len][BE16 type][00 00][payload]`; non-empty payloads encrypted on the sender's counter (ours continues at 5, the console's starts at 1); len > 8192 = desync.

| Type | Dir | Meaning |
|---|---|---|
| 0x0033 | in | SESSION_ID `[len][ascii]` |
| 0x00fe | in | heartbeat request |
| 0x01fe | out | heartbeat reply (empty) |
| 0x0004 | in | login passcode required |
| 0x8004 | out | passcode, 4 ASCII digits |
| 0x0005 | in | login result: 0 ok, 1 wrong |
| 0x0013 | out | DualSense enable `00 40 00` |
| 0x0011 | out | DualSense connect `a0 ab 51 bd d1 7e 00 00 ff ff ff ff ff 00 00 00` |

Session id: accept if >= 24 alphanumeric chars and the length matches; otherwise use decimal (unix seconds % 1000000) followed by base64 of 48 random bytes. Wait 15 s for it. No explicit stop message: send Takion DISCONNECT, wait 1 s, close ctrl. The console holds the slot ~12 s after a clean stop, ~35 s after a drop; back off 30 s after in-use.

## 4. Takion handshake (UDP 9296)

Control header as in stream.md. Local tag = random u32 with bit 0 set; local TSN starts at it.
INIT: tag 0, key_pos 0, payload = local tag, a_rwnd 0x00019000, out streams 0x0064, in streams 0x0064, initial TSN = local tag; 3 tries x 5 s.
INIT_ACK: payload[0..4] console tag (non-zero), payload[0x10..0x30] cookie; console TSNs start at its tag.
COOKIE: header tag = console tag, payload = cookie; wait for COOKIE_ACK.

BIG (channel 1): TakionMessage {1: 0, 2: {1: 12, 2: session id, 3: launch spec, 4: `00 00 00 00`, 5: 65-byte uncompressed public key, 6: 32-byte signature}}.
Launch spec: handshake key = 16 random bytes; JSON (template in PS5Upload `rp_stream/mod.rs` 682-708: resolution width/height, maxFps, network.bwKbpsSent, network.mtu, network.rtt 1, videoCodec avc/hevc, dynamicRange SDR/HDR, handshakeKey base64, fixed sessionId "sessionId4321", bwLoss 0.001000, ports [53,2053], slotId 1, adaptiveStreamMode "resize" and fixed app/konan/game/user objects); append 0x00; XOR with the ctrl keystream at counter 0 (AES-CFB of zeros under bright, IV(0)); base64.
BANG: {1: 1, 3: {3 encrypted_key_accepted, 4 version_accepted (both true), 8 console public key, 9 console signature}}.

ECDH on secp256k1. Signature = HMAC(handshake key, own 65-byte public key); verify the console's the same way. Secret = 32-byte X coordinate. Keys for index 2 (local) and 3 (remote): h = HMAC(secret, 01 || index || 00 || handshake key || 01 00); AES key = h[0..16], base IV = h[16..32]. gmac_base = fold(SHA-256(key || base IV)), fold(md)[i] = md[i] ^ md[i+16].

After BANG: crypt on; wait up to 10 s for STREAMINFO (may arrive first); send STREAMINFOACK (`08 0e`, channel 9) and CONTROLLERCONNECTION (type 21, field 22 = {2: 1, 3: 2 or 6}, channel 1).

## 5. GKCrypt

IV + n = 128-bit little-endian add. Keystream block k = AES-128-ECB(key, IV + k); byte p = block p/16 byte p%16; XOR to encrypt/decrypt.
GMAC: AES-GCM with 16-byte IV = base IV + key_pos/16 (non-96-bit IV, J0 via GHASH), empty plaintext, AAD = whole packet with MAC zeroed (and key_pos zeroed for control and congestion), first 4 tag bytes. GMAC key: key_index = (key_pos - 1) / 45000 (min 0); index 0 uses gmac_base; otherwise fold(SHA-256(gmac_base || (base IV + key_index * 44910))).

## 6. Console helper (our payload)

`libSceRemoteplay.sprx` (dlopen from /system/common/lib, /system_ex/common/lib, /system/priv/lib): sceRemoteplayInitialize(0, 0) (0x80FC0003 = already done), sceRemoteplayGeneratePinCode(uint32_t*) -> `%08u` of pin % 10^8 (0x80FC0101 = in use, 300 s window), sceRemoteplayConfirmDeviceRegist(uint32_t *status, uint32_t *err) (2 paired, 3 failed, 4 aborted; only after the client handshake), sceRemoteplayNotifyPinCodeError(1).
User: sceUserServiceInitialize(NULL), sceUserServiceGetForegroundUser, else first entry of sceUserServiceGetLoginUserIdList with a non-zero account id.
Registry ids = (slot - 1) * 0x10000 + base (fallback base when out of range): user_id 0x07800100 / 0x07940100; account_id (8 B) 0x07800500 / 0x07940500; per-user RP enable (FW >= 10) 0x07807801 / 0x07947801; account type ("np") 0x0780B007 / 0x0794B007; paired devices 0x41010100 / 0x41010200 / 0x41010400 (slots 1-32). Global Enable Remote Play 0x41810000 (set to 1 before generating a PIN).
Prerequisites: signed-in user with an activated account (offline activation then restart), Remote Play enabled. Manual alternative: Settings > System > Remote Play > Link Device PIN.
