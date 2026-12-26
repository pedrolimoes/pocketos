# Making apps for PocketOS

There are two kinds of extension:

| | Decks | Native apps |
|---|---|---|
| What | A JSON file with buttons for your computer | C++ compiled into the firmware |
| Install | Copy to the memory card | Rebuild and flash |
| Can do | Only what the companion already allows this device | Anything |

Downloadable native apps do not exist on purpose: the ESP32-S3 has no way to
isolate one app from another, so unsigned code would own the whole device,
including the pairing keys.

## Decks

Put files in `pocketos/decks/` on the memory card (simulator: the `sdcard` folder in
its state folder), then open **Decks**. Example: [obs-studio.json](../sdk/decks/obs-studio.json).

```json
{
  "pocketos_deck": 1,
  "name": "My deck",
  "icon": "zap",
  "description": "One line under the name",
  "buttons": [
    {"name": "Save all", "icon": "save", "color": "#35c26e",
     "steps": [{"key": "s", "mods": ["ctrl", "shift"]}]}
  ]
}
```

A step has exactly one of these keys. Steps run in order and stop at the first error.

| Step | Effect | Permission in the companion |
|---|---|---|
| `"key"` with optional `"mods"` | Presses a shortcut | Mouse and keyboard |
| `"text"` | Types up to 500 characters | Mouse and keyboard |
| `"launch"` | Starts an app from the companion's list, by its id | Launch apps |
| `"macro"` | Runs a macro defined in the companion, by its id | Run macros |
| `"media"` | `toggle`, `next`, `prev` | Media control |

Limits: 16 KB per file, 24 buttons, 8 steps per button. A bad file is listed with
the reason and is not loaded.

## Native apps

Start from [sdk/examples/counter.cpp](../sdk/examples/counter.cpp). To see it running:

```powershell
cmake -S . -B build/sim -DPOCKETOS_SDK_EXAMPLES=ON
```

```powershell
python scripts/build_sim.py
```

### Registration

```cpp
void add_counter() {
    apps::add({"counter", "Counter", ICON_PLUS, 0x2F7D5B, "Tools", "SDK example", counter_screen, true});
}
```

Fields: id, name, icon, tile colour, group, description, function that creates the
first screen, and whether it starts on the home screen.

### Lifecycle

| Moment | What runs |
|---|---|
| Opened | the factory, then `build` |
| Covered or left | `on_hide`: stop timers and polling here |
| Visible again | `on_show` |
| Closed | the destructor. Subscriptions and `Timer` members stop by themselves |

### Rules

1. Everything runs on the UI thread and must return within a few milliseconds.
2. Slow work goes to `run_background(work, done)`. `work` may not touch widgets.
3. Never keep a widget pointer in a callback that can outlive the screen. Wrap it
   with `screen->guard(...)`.
4. Keep state in the screen object, not in globals, so closing the app frees it.
5. Text from a network or a file goes through `clean_text` before display.

### Services

| Need | Use | Header |
|---|---|---|
| Widgets | `ui::page`, `row`, `button`, `card`, `toast`, `confirm`, `choose` | `ui/kit.h` |
| Navigation | `nav::push`, `nav::back`, `nav::open` | `pos/app.h` |
| Settings | `settings::get`, `settings::set` | `pos/os.h` |
| Files | `store::read`, `store::write` (atomic) | `pos/os.h` |
| Notifications | `notifications::push` | `pos/os.h` |
| Computer | `link::request`, `link::has_cap` | `pos/link.h` |
| Hardware | `hal()` | `hardware/pos_hal.h` |

Prefix your settings and file names with the app id.
Test an app by writing a script like those in `tests/ui/`.
