# The TailChaser API

For a display, a knob on the desk, a script: read what a node is doing, and
block its receiver or its transmitter from far away.

- Same port as the status page (`[status] http_port`, 8080), plain HTTP.
- A key is made in the admin portal (`http://<node>:8080/admin` → API keys).
  A **read** key may read; a **control** key may also block.
- The key goes in a header, either one:
  `Authorization: Bearer <key>` or `X-API-Key: <key>`.
- Every answer is JSON. An error is `{"ok":false,"error":"..."}` with the
  status `401` (no key, or not a key of this node), `403` (a read key that
  tries to block) or `404`.
- **Which node to ask:** a transmitter, a duplex or a simplex node. A split
  repeater answers at its transmit site — what its receive site shows is in
  there as `remote_receiver`, and blocking the receiver there blocks what
  comes from the receive site. A `tailchaser-receiver` does not have to be
  asked anything.

## `GET /api/v1/block`

```json
{"rx":false,"tx":false}
```

## `POST /api/v1/block`  (control key)

Name what has to change; what is not named stays as it is. The answer is the
state after the call, in the same form as the `GET`.

```sh
curl -H "X-API-Key: KEY" -d "tx=1"            http://node:8080/api/v1/block   # form
curl -H "X-API-Key: KEY" -d '{"rx":true}'     http://node:8080/api/v1/block   # JSON
curl -H "X-API-Key: KEY" -X POST "http://node:8080/api/v1/block?rx=0&tx=0"    # in the address
```

Values: `1` / `0`, `true` / `false`, `on`.

- **`rx` blocked:** the receiver is a squelch that never opens — nothing it
  hears is repeated or sent to the talkgroup.
- **`tx` blocked:** the transmitter is not keyed, whatever comes in: no
  repeating, no talkgroup audio, no identification, no announcement.
- A block is kept: it is still there after a restart or a power cut, until it
  is released. The node's log says who set it (the key's name) and from where.

## `GET /api/v1/status`

Everything the status page shows; the same as `/status.json`, which needs no
key. What a small device wants from it:

| Field | |
|---|---|
| `role` | `simplex` · `duplex` · `receiver` · `transmitter` · `sdrreceiver` |
| `has.rx` `has.tx` `has.reflector` `has.repeater` | what this program has |
| `block.rx` `block.tx` | what is blocked |
| `ident.callsign` | the callsign |
| `radio.freq_mhz` `radio.freq_tx_mhz` `radio.ctcss_rx` `radio.ctcss_tx` `radio.bandwidth` | the radio |
| `tx.keyed` `tx.why` `tx.keyed_ms` | on the air, why (`talkgroup audio`, `announcement`, …), for how long |
| `gate.cos` | the squelch is open |
| `gate.open` | …and what is received is passed on (a voice was heard) |
| `gate.rssi` (`gate.rssi_lo`, `gate.rssi_hi`) | signal strength, raw; `rssi_lo` = S1, `rssi_hi` = S9+60; −1 = no signal. On a transmit site it is what the receiver that has the over reports (0..100), so the same field works on every program; `remote_receiver.gate.rssi` is that receiver's own raw reading |
| `gate.lockout_left_ms` | the input is closed for this much longer: a kerchunker (`[gate] lockout_after`); 0 = open |
| `gate.level_db` | receive audio level, dBFS |
| `ctcss.open` `ctcss.level_db` `ctcss.snr_db` | the tone squelch in software, when `ctcss.detect` |
| `link.connected` `link.tg` `link.home_tg` `link.talker` | the talkgroup link: logged in, talkgroup now, talkgroup at rest, who is talking (`""` = nobody) |
| `receiver.connected` `receiver.squelch` `receiver.siglev` | a transmit site: its link to the receive site |
| `voter.active` | who has the over: `-1` nobody, `0` the receiver in the box, `1`… the first, second… of `voter.receivers` |
| `voter.receivers[]` | the receivers elsewhere this node votes with: `name`, `peer`, `connected`, `squelch`, `ignored` (open, but not listened to: a late copy, or the node's own transmitter), `siglev`, `active`, `overs`, `lag_ms` (how far behind it is, 0 = not seen yet), `lag_set` (true: from `[receiverN] lag_ms`; false: learned from shared overs) |
| `sdr` | a receiver that listens with an SDR (tailchaser-sdrreceiver, or a tailchaser-receiver with an `[sdr]` section): `type`, `local` (true: an RTL-SDR or HydraSDR on the USB port; false: a web SDR), `url`, `connected`, `listening`, `state` (in words), `smeter_db` (a web SDR's own meter; on USB the channel power in dB below full scale), `buffer_ms`, `rate`, `connects`, `underruns`, `dropped_ms` |
| `noise.level_db` | the hiss above the speech band, dBFS — what an SDR receiver's squelch and signal strength are made from |
| `remote_receiver` | a transmit site: the receive site's whole status (the same fields), or `null` when it does not answer |
| `station` | the station on the input now, by the data frame it sends under its own voice (`[subaudio] input`, [SUBAUDIO-INPUT.md](SUBAUDIO-INPUT.md)): `decode` (the node listens for it), `call` (`""` = nobody, or it sent no frame), `radio` (`"PortaRF"`; `""` = not said, or a type without a name), `type` (its number, 0 = not said), `firmware` (`"1.2.3"`, `""` = not said), `power_w` (watts, 0 = not said), `frames` (frames heard in this opening), `level_db` (the data as it was received, dBFS), `total_frames` (since the start), and `position` only when the station said where it is: `lat` and `lon` (degrees, north and east positive, five decimals), `ambiguity` (0 = as exact as the radio has it, 1 to 4 = given to a tenth of a minute, a minute, ten minutes, a degree) and `heard` (the time that frame came in, seconds since 1970). It is empty again when the squelch opening has ended. On a node with receivers elsewhere it is what the receiver that has the over heard, as its link told it |
| `advice` | the advice to a station on the input (`[advice]`, README "Advice to a station on the input"): `enabled` (this node gives it), `count` (said since the start), `last` (when, seconds since 1970; 0 = never), `kind` (`clip`, `low`, `wide`; `""` = never), `call` (the station, when its data frame named it) |
| `history[]` | the last squelch openings: `t`, `ms`, `pass`, `like`, `level_db`, `rssi`, `tg`, `sent`; and `station` (`call`, `radio`, `type`, `firmware`, `power_w`, `frames`, `level_db`, and `position` as above when it said one) only when the station sent a data frame |
| `net_history[]` | the last overs from the talkgroup: `t`, `ms`, `call`, `tg`, `outcome` |
| `uptime_s` `version` `board` | the node |

The status changes about three times a second; asking once or twice a second
is plenty. The server answers one request at a time and closes the
connection after each (`Connection: close`).

## The audio: `/monitor/rx`, `/monitor/tx`

With `[status] monitor = true` (the status has `"monitor": true` then), two
websockets carry the audio of the receiver and of what is transmitted:
binary messages of 16-bit little-endian mono PCM, 16 kHz, about 100 ms each.
`/monitor/tx` has messages only while something is sent — none in the quiet
tail; the last one of an over is shorter and follows within 60 ms.
No key: it is the status page's "Listen" card. `404` when it is off, `503` when
four listeners are there already.

## The box itself: `/admin/api/...`

These are what the admin page itself talks to, for Tailscale, the SSH keys
and the first setup. They are for a browser that is logged in, not for an API
key:

- the session cookie of `POST /admin/api/login` (`user=admin&pass=...`);
- every `POST` carries the header `X-TailChaser: 1` and a form body
  (`application/x-www-form-urlencoded`);
- with the first password (`admin`) they answer `403`: change it first;
- an answer is JSON; what could not be done is `{"ok":false,"error":"..."}`
  with status `200`, in words for the person at the page;
- they exist where the root helper is installed (the ready-made image, or
  `sudo make install-system`); elsewhere they answer `404`.
  `GET /admin/api/session` says which: `"system":true`, and `"setup":true`
  while the box is not set up (`"role":"setup"`).

| | |
|---|---|
| `GET system` | `{"ok":true,"tailscale":{...},"ssh":{...},"sound":{...}}` — the state, see below |
| `POST tailscale/login` | joins with a login link. `hostname=` (optional: the name on the tailnet), `ssh=1` (optional: Tailscale SSH). Answers within a few seconds, like `GET system`, with `tailscale.login_url` set: show that link, and ask `GET system` every few seconds until `tailscale.state` is `connected`. Nobody logs in within 15 minutes: Tailscale is off again |
| `POST tailscale/up` | joins with an auth key: `authkey=tskey-auth-...`, and `hostname=`, `ssh=1` as above. Up to a minute. Answers like `GET system` |
| `POST tailscale/down` | leaves the tailnet (or gives up a login that still waits) and switches Tailscale off. Answers like `GET system` |
| `POST ssh/add` | `key=ssh-ed25519 AAAA... name` — one public key, no options in front. Answers like `GET system` |
| `POST ssh/remove` | `fingerprint=SHA256:...` as listed. Answers like `GET system` |
| `POST reboot` | the box restarts a second later |
| `POST setup/again` | `pass=<the admin password>`. The program stops, the setup pages come back. Not on the setup pages themselves |

The state:

| Field | |
|---|---|
| `tailscale.installed` | the `tailscale` command is on the box |
| `tailscale.state` | `off` · `not joined` · `waiting for your login` · `starting` · `connected` · `stopped` · `not installed` |
| `tailscale.login_url` | the link to log in with, while Tailscale waits for it (`""` otherwise) |
| `tailscale.ssh` | Tailscale SSH is on (while connected) |
| `tailscale.hostname` `tailscale.name` `tailscale.ip` `tailscale.tailnet` | the box's name, its full name (`on0xxx.tail1234.ts.net`), its IPv4 address and the tailnet — `name`, `ip` and `tailnet` only while connected |
| `ssh.user` | the login user the keys are for (`""`: none is set) |
| `ssh.running` | the SSH server is on |
| `ssh.keys[]` | `type`, `bits`, `fingerprint`, `comment` — never more of the key than that |
| `ssh.max` | how many keys there can be |
| `sound.audio` `sound.board` | `wm8960` · `tlv320` · `none`, and `rptr` · `none`: what the setup chose |

An auth key is never part of an answer and never in the log.

On a box that is not set up (`tailchaser-setup`, the ready-made image):

| | |
|---|---|
| `GET setup` | `{"failed":"...","audio":[[value,label],...],"roles":[...]}`. Per role: `role`, `title`, `what`, `sound` (it has a sound card), `has_conf` (a configuration of it is on the box) and `fields[]`: `name` (`section.key`), `label`, `hint`, `required`, `secret`, `choices` (`"a\|b"` or `""`). `failed`: why the last setup was taken back, or `""` |
| `POST setup/preview` | the same form as `POST setup`; answers with the configuration file that would be written, as text |
| `POST setup` | `role=`, `audio=wm8960\|tlv320\|none`, `board=rptr\|none`, and one value per field by its `name` (`reflector.callsign=ON0XXX`). `keep=1` starts from the configuration on the box instead of the example; `conf=<the whole file>` is written as it is, in place of the fields. Answers `{"ok":true,"role":"duplex","reboot":false}`; `reboot`: the box restarts for the sound card. A configuration the program refuses: `{"ok":false,"error":"...","said":"<what it printed>"}` |

After `POST setup` the program starts on the same port within a few seconds
(or after the reboot), and `GET /admin/api/session` says `"setup":false`. If
it does not come up the setup pages are back, with `failed` set: after half a
minute or so when the program gives up or is started again three times, after
two minutes at the latest.

### The levels: `/admin/api/levels...`

On a role program, not on the setup pages. The same login as above;
`GET /admin/api/session` says `"levels":true` where there are any.

| | |
|---|---|
| `GET levels` | the levels as they are, and the measurement: see below |
| `POST levels/measure` | starts a measurement of the input level. `seconds=` (optional, 5 to 120; 30). Answers `{"ok":true}` at once; then ask `GET levels` twice a second until `m.state` is no longer `measuring`. While it runs receiver and transmitter are held: nothing is transmitted, nothing goes to the talkgroup |
| `POST levels/cancel` | stops it; nothing is changed |
| `POST levels/output` | `level_db=` (`[tx] level_db`, -40 to 20) and/or `playback_pct=` (`[audio] playback_pct`, 0 to 100). On the air at once, and written to the configuration |
| `POST levels/test` | a test transmission (the tones of `USR1`), at the next quiet moment. **It transmits.** Refused while a measurement runs |

`GET levels`:

| | |
|---|---|
| `measure`, `tx` | there is a receiver on a sound card to measure; there is a transmitter |
| `card`, `settable` | `WM8960`, `TLV320AIC3204`, `other`, `a file`; whether TailChaser sets its levels |
| `capture_pct`, `capture_db` | `[audio] capture_pct` (`-1`: keep) and what it is in dB of gain |
| `playback_pct`, `playback_db`, `tx_level_db` | the same for the output, and `[tx] level_db` |
| `target_db`, `peak_max_db` | what the input gain is set for: speech at -24 dBFS, no peak above -9 dBFS |
| `m.state` | `none` · `measuring` · `good` · `too weak` · `too loud` · `clipped` · `no audio` · `no voice` · `cancelled` |
| `m.seconds`, `m.elapsed_ms`, `m.voiced_ms`, `m.need_ms` | how long it takes, how far it is, how much of it had a voice in it, how much voice a result needs |
| `m.speech_db`, `m.peak_db`, `m.all_db`, `m.now_db` | dBFS: the speech (RMS over the frames with a voice), the highest sample, everything, the last 20 ms |
| `m.clipped` | samples at full scale |
| `m.change_db` | what the input gain should change by |
| `m.from_pct`, `m.to_pct`, `m.applied_db`, `m.saved` | what was done: `capture_pct` before and after (`to_pct` `-1`: nothing was changed), the step in dB, and whether it is in the configuration |
| `m.note` | the result in plain words, as the page shows it. A measurement that did not start (the node is busy) says so here, with `m.state` `none` |

## On a microcontroller

```
GET /api/v1/status HTTP/1.0
Host: node
X-API-Key: tc_...

```

HTTP/1.0 is fine, there is no TLS, no chunked encoding, and `Content-Length`
is always there. The status is 2–8 kB of JSON (more with `remote_receiver`
and a full history): a streaming parser that picks the few fields it shows
keeps it out of RAM.
