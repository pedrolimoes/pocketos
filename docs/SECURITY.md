# Security

## What is protected against

| Threat | Defence |
|---|---|
| Someone on the same Wi-Fi connects | Only paired devices pass; pairing is open for two minutes after you ask for it |
| Someone in the middle while pairing | Both certificates and nonces are part of the six-digit code, so the codes differ |
| Someone in the middle later | The certificate is pinned; a different one is refused |
| Recorded traffic is replayed | TLS, fresh nonces per connection, strict sequence numbers |
| Guessing the secret | 256-bit random secret; five failures lock the address for a minute |
| A stolen device | Revoke it in the companion. Risky permissions are off by default |
| The device asks for something else | Capability check on every call, against the current list |
| Path tricks such as `..`, links, drive letters | Paths are resolved first, then compared with the approved folder |
| Hostile agent output | Treated as plain text, control characters removed, sizes limited |
| The service is reachable from the internet | Bound to 127.0.0.1 until LAN is enabled; public addresses are dropped even then |

## Where secrets are

| Secret | Place |
|---|---|
| Companion master key | Windows Credential Manager or macOS Keychain |
| Pairing secrets on the computer | Encrypted file, AES-GCM with the master key |
| Pairing secrets on the device | NVS flash partition |
| Claude and OpenAI sign-ins | Stay with their own CLIs. PocketOS never reads, copies or sends them |

Logs contain method names, ids and sizes. They do not contain prompts, file
contents, clipboard text or keys.

## Known gaps

- **Flash encryption is off.** Someone who holds the device and a USB cable can
  read its pairing secret and Wi-Fi password. Turning on flash encryption and
  secure boot burns fuses permanently, so it is left as a decision for after the
  board is verified. Until then revoke a lost device and change the Wi-Fi password.
- **The Mac app is not signed by a developer known to Apple**, and the Windows app is not signed
  at all. Only install one that you built or whose source you trust.
- **The background picture** can be fetched by every paired device, and the device keeps
  it unencrypted. Choose one you do not mind showing.
- **The simulator stores its secrets in plain files** in its state folder. It is a
  development tool.
- **The PIN stops people, not laboratories.** It is optional, has four to eight digits
  and makes wrong tries wait. Because flash is not encrypted, someone who reads the
  flash can try all PINs offline.
- **Firmware updates are not signed**, and there is no over-the-air download yet.
- **`agent.approve` is powerful.** It lets the device allow commands an agent wants
  to run. It is off by default.
- **Input control equals sitting at the keyboard.** A device with that permission
  can type anything, including into a terminal. It is off by default.
- No independent audit has been done.

## If a device is lost

```powershell
pocketos-companion devices
```

```powershell
pocketos-companion revoke DEVICE
```

Its connection closes at once.
