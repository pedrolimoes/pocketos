# PocketOS Link Protocol, version 1

The link between a PocketOS device (or the simulator, which runs the same client
code) and the companion service on a computer.

Design goals: small enough for an ESP32-S3, no home-made cryptography, nothing
reachable from the internet, every action checked against a capability.

## 1. Discovery (UDP 47810)

Optional. The device broadcasts the ASCII datagram `POCKETOS?1`, three times in
case one is lost. The simulator sends it to every network its computer is on. A
companion with LAN access enabled answers the sender with one JSON datagram:

```json
{"pocketos":1,"pc_id":"9f2c...","name":"Gaming PC","os":"windows","port":47811}
```

Discovery data is untrusted. It only fills in an address; trust comes from the
pinned certificate. Manual host/port entry is always available.

A device that cannot reach its paired computer, or meets another certificate at
the stored address, sends the same question. It tries the answers with the right
`pc_id`, sends nothing to one without the pinned certificate, and stores a new
address only after authentication succeeded.

## 2. Transport (TCP 47811)

TLS 1.2 or 1.3. The companion has a self-signed ECDSA P-256 certificate created
on first run. Let `fp` = SHA-256 of the certificate DER (32 bytes).

* Unpaired: the device accepts any certificate **only** to run pairing.
* Paired: the device aborts unless `fp` equals the pinned value.

The companion binds `127.0.0.1` unless the user turns on LAN access. Peers that
are not loopback, link-local or private addresses are always dropped.

### Frames

```
u8 type | u24 length (big endian) | payload
```

| type | payload | max length |
|------|---------|-----------|
| 0x01 | one UTF-8 JSON object | 16384 |
| 0x02 | binary chunk: `u32 xfer` `u32 offset` (big endian), data | 4104 |

An oversized frame, unknown type, or invalid JSON closes the connection.
Binary frames only travel companion to device.

## 3. Handshake

All `b64` values are standard base64 with padding. `||` is byte concatenation;
strings are UTF-8 without terminator.

```
D>C {"t":"hello","v":1,"device_id":"<32 hex>","name":"PocketOS","model":"simulator","fw":"0.1.0"}
C>D {"t":"hello","v":1,"pc_id":"<32 hex>","name":"...","os":"windows|macos|linux",
     "nonce":b64(32) = snonce,"known":true|false,"pairing":true|false}
```

A version mismatch gets `{"t":"bye","code":"version","msg":"..."}` and a close.

### 3.1 Authentication (known device)

```
D>C {"t":"auth","cnonce":b64(32),"mac":b64(HMAC-SHA256(secret,
      "pocketos-auth-v1 client" || device_id || snonce || cnonce || fp))}
C>D {"t":"auth_ok","mac":b64(HMAC-SHA256(secret,
      "pocketos-auth-v1 server" || device_id || cnonce || snonce || fp)),
     "expires_in":43200,"caps":["monitor.read",...]}
```

Both sides verify in constant time. Failure: `{"t":"bye","code":"auth"}`.
Five failures from one address within a minute lock that address out for a minute
(`bye`, code `locked`).

### 3.2 Pairing (numeric comparison)

Only possible while the user has pairing mode open on the computer (2 minutes).

```
D>C {"t":"pair_begin","commit":b64(SHA-256("pocketos-pair-v1" || nd || device_id || fp))}
C>D {"t":"pair_nonce","ns":b64(32)}
D>C {"t":"pair_reveal","nd":b64(32)}          companion checks the commitment
      both sides: code = u32be(SHA-256("pocketos-sas-v1" || fp || nd || ns || device_id)[0..4]) mod 1000000
      both sides show the six digits
D>C {"t":"pair_confirm"}                      user tapped "Codes match" on the device
C>D {"t":"pair_ok","secret":b64(32),"caps":[...]}   after the user also approved on the computer
```

`fp` is part of the code, so a machine in the middle (which must present its own
certificate) produces different digits. The commitment stops either side from
searching for a nonce that forces a match: an attacker gets one guess in a
million per attempt. Rejection or timeout: `bye` with `pair_denied`,
`pair_timeout` or `pair_closed`. After `pair_ok` the device stores
`fp` and `secret`, disconnects, and reconnects with authentication.

## 4. Messages after authentication

```
D>C {"t":"req","id":7,"seq":1,"m":"pc.info","p":{}}
C>D {"t":"res","id":7,"ok":true,"r":{...}}
C>D {"t":"res","id":7,"ok":false,"e":{"code":"denied","msg":"..."}}
C>D {"t":"evt","seq":1,"n":"agent.event","p":{...}}
```

* `seq` starts at 1 per connection and must rise by exactly 1 in each direction.
  A gap or repeat closes the connection (`bye`, code `seq`). Together with fresh
  nonces and TLS this rejects replays.
* Either side sends `{"t":"ping"}` / `{"t":"pong"}`; 30 s of silence is a dead link.
  The device pings every 10 s.
* The session ends after `expires_in` seconds (`bye`, code `expired`); the device
  authenticates again.
* Unknown fields are ignored, unknown methods give `unknown_method`.

Error codes: `bad_request`, `unknown_method`, `denied` (capability missing),
`rate_limited`, `not_found`, `unsupported`, `unavailable`, `confirm_required`,
`busy`, `internal`.

### Capabilities

| capability | default after pairing | covers |
|---|---|---|
| `monitor.read` | on | metrics, process list |
| `media.control` | on | playback, volume, artwork |
| `apps.launch` | on | launching configured apps, listing and focusing windows |
| `agent.use` | on | prompts, output, sessions, assistant |
| `agent.approve` | off | answering an agent's permission requests |
| `input.control` | off | mouse, keyboard |
| `power.control` | off | lock, sleep, restart, shutdown |
| `clipboard.sync` | off | reading and writing the clipboard |
| `screen.capture` | off | screenshot previews |
| `files.read` | off | listing and previewing files in approved folders |
| `macros.run` | off | user-defined macros |

When the user changes a device's capabilities while it is connected, the companion
sends event `caps` with `{caps:[...]}`; the new set applies at once.

There is no remote shell method. Apps and macros run only what the user
configured on the computer; the device sends an id, never a command.

### Rate limits (per device)

30 requests/s with a burst of 60; `input.*` 120/s with a burst of 240;
`agent.start` and `assistant.ask` 12 per minute; `pc.power` 6 per minute.

## 5. Methods

Text fields sent to the device are clipped so any frame stays under 16 KiB.
Times are Unix seconds. A value the platform cannot supply is `null`, never a guess.

### Computer
| method | params | result |
|---|---|---|
| `pc.info` | | `{name, os, os_version, cpu, cores, ram_total, gpu, macs:["aa:bb:.."], broadcast, companion_version, features:{<feature>:bool}, dry_run}` |
| `pc.apps` | | `{apps:[{id,name,icon,color}]}` icon is a PocketOS icon name, color is `"#rrggbb"` |
| `pc.launch` | `{id}` | `{}` |
| `pc.windows` | | `{windows:[{id,title,app,active}]}` max 24 |
| `pc.focus` | `{id}` | `{}` |
| `pc.volume` | `{level?:0-100, muted?:bool}` | `{level, muted}` (no params reads) |
| `pc.power` | `{action:"lock"\|"sleep"\|"restart"\|"shutdown"}` | `{confirm:token, expires_in:15}`; `lock` runs at once and returns `{done:true}` |
| `pc.power_confirm` | `{confirm:token}` | `{done:true, dry_run:bool}` token is single use |
| `pc.clipboard_get` | | `{text}` max 4096 bytes |
| `pc.clipboard_set` | `{text}` | `{}` |
| `pc.screenshot` | `{w,h}` max 320x320 | `{xfer,w,h,size,fmt:"rgb565le"}` then binary frames |
| `pc.background` | `{w,h}` max 320x320 | the picture the user chose for devices, cropped to exactly `w` x `h`: `{xfer,w,h,size,fmt}` then binary frames; `not_found` when none is chosen. Needs no capability |
| `pc.macros` | | `{macros:[{id,name,icon,color}]}` |
| `pc.macro_run` | `{id}` | `{}` |

### Input
| method | params |
|---|---|
| `input.move` | `{dx,dy}` pixels, each clamped to ±400 |
| `input.button` | `{button:"left"\|"right"\|"middle", action:"click"\|"double"\|"down"\|"up"}` |
| `input.scroll` | `{dy, dx?}` in wheel notches, may be fractional |
| `input.text` | `{text}` max 512 bytes |
| `input.key` | `{key, mods?:["ctrl","alt","shift","meta"]}` |

Keys: single characters, `enter esc tab space backspace delete insert up down left right home end pageup pagedown f1..f12`.
A lost connection releases every held button and modifier.

### Media
| method | params | result |
|---|---|---|
| `media.get` | | `{available, title, artist, album, app, playing, position, duration, art_id, can:{...}}` seconds or `null` |
| `media.cmd` | `{cmd:"play"\|"pause"\|"toggle"\|"next"\|"prev"\|"shuffle"\|"repeat"}` | `{}` |
| `media.art` | `{size}` max 160 | `{xfer,w,h,size,fmt}` then binary frames; `not_found` when there is none |
| `media.subscribe` | `{on:bool}` | `{}` then `media.state` events on change |

### Monitor
| method | params | result |
|---|---|---|
| `monitor.get` | | sample |
| `monitor.subscribe` | `{interval_ms:500..10000}` or `{interval_ms:0}` to stop | `{}` then `monitor.sample` events |
| `monitor.processes` | `{sort:"cpu"\|"ram", limit:<=30}` | `{processes:[{name,cpu,ram}]}` |

Sample: `{ts, cpu, gpu, ram, ram_used, ram_total, cpu_temp, gpu_temp, disk_used,
disk_total, disk_name, net_down, net_up, uptime, battery, charging, unsupported:{<field>:"reason"}}`.
Percentages 0-100 (one decimal), bytes, bytes/s, °C, seconds.

### Agents
Agent ids: `claude`, `codex`; adapters may add more.

| method | params | result |
|---|---|---|
| `agent.list` | | `{agents:[{id,name,available,reason,version,experimental,can:{resume,cancel,approve,usage}}]}` |
| `agent.projects` | | `{projects:[{id,name,path}]}` approved folders only |
| `agent.sessions` | `{agent,project}` | `{sessions:[{id,title,updated}]}` newest 20 |
| `agent.history` | `{agent,project,session}` | `{messages:[{role:"user"\|"agent",text}]}` last 20, clipped |
| `agent.start` | `{agent,project,text,session?}` | `{run}`; `session` resumes it, otherwise a new one |
| `agent.runs` | | `{runs:[{run,agent,project,session,title,state,started,last_n}]}` |
| `agent.attach` | `{run,from}` | `{run,state,last_n}` then replays buffered events with `n >= from`, then live |
| `agent.cancel` | `{run}` | `{}` |
| `agent.approve` | `{run,req,decision:"allow"\|"deny"}` | `{}` |
| `agent.usage` | `{agent}` | `{available,reason,windows:[{label,used_pct,resets_at}]}` as reported by the agent |

Event `agent.event`: `{run,n,ts,kind,...}` with `n` rising from 1 within a run.

| kind | fields |
|---|---|
| `state` | `state:"starting"\|"working"\|"waiting"\|"done"\|"failed"\|"cancelled"`, `session?` |
| `text` | `text`: agent prose, coalesced to at most ~10 events/s; append to the previous text |
| `tool` | `id`, `name`, `detail` (one line), `status:"running"\|"ok"\|"error"` |
| `approval` | `req`, `title`, `detail`, `expires_in`; `detail` is the exact command or file |
| `approval_done` | `req`, `decision`, `by:"device"\|"computer"\|"timeout"` |
| `error` | `text` |
| `result` | `duration_ms`, `tokens_in`, `tokens_out`, `cost_usd` (each may be null), `text` clipped summary |

Runs belong to the companion, so they survive a dropped link. The device
re-attaches from the last `n` it saw. The companion keeps the last 500 events
of a run and the last 20 runs. No percentage is ever reported, because neither
agent provides one.

An approval that nobody answers within 5 minutes is denied. Permission
rules the user already configured for the agent stay in force; the companion
never enables a bypass mode.

### Assistant
| method | params | result |
|---|---|---|
| `assistant.models` | | `{backends:[{id,name,available,reason,models:[...]}]}` |
| `assistant.ask` | `{chat,text,backend?,model?}` | `{run}` then `assistant.event` `{run,n,kind:"text"\|"error"\|"done",text}` |
| `assistant.cancel` | `{run}` | `{}` |
| `assistant.reset` | `{chat}` | `{}` |

### Files
| method | params | result |
|---|---|---|
| `files.roots` | | `{roots:[{id,name}]}` |
| `files.list` | `{root,path}` | `{entries:[{name,dir,size,mtime}],truncated}` max 100 |
| `files.read` | `{root,path,offset?}` | `{text,size,next}` UTF-8 text only, 6 KiB per call |

Paths are relative to the root and resolved with symlinks followed; anything
that ends up outside the root is `denied`.

### Notifications
Event `notify`: `{id,title,body,level:"info"|"success"|"warning"|"error",app}`.
