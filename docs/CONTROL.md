# Control commands

One list of named commands that more than one front end can run. Today that is a local socket, for scripts, AI agents
and `tools/swctl.py`, and the in-game console. Each command is either player safe (it only reads state or copies text, it cannot break the game)
or developer only.

## Who may run what

| | player safe commands | developer commands |
|---|---|---|
| normal start | yes | no |
| `SAVAGEWIND_DEV=1`, or `-dev` on the command line | yes | yes |
| `SAVAGEWIND_CONTROL=<port>` | yes | yes |
| Companion apps switch or `SAVAGEWIND_COMPANION=<port>` | console: yes; companion socket: only the read-only ones | no |

A normal start has no socket and no developer commands: they are not listed by `help`, not run, and answer
`Unknown command`. `SAVAGEWIND_CONTROL=<port>` also opens the socket, `SAVAGEWIND_DEV=1` only unlocks the developer
commands in the in-game console.

The socket listens on `127.0.0.1` only (not reachable from the network). A connection whose first line is an HTTP
request (a web page in a browser on the same machine can send one to `127.0.0.1`) is closed before anything runs.

```
SAVAGEWIND_CONTROL=7777 ./savagewind        (Windows: set the variable, then start savagewind.exe)
python tools/swctl.py state
```

A command is player safe when its entry in the table has the `CONTROL_PLAYER` flag (`runtime/control.h`). Leave the flag
off for anything that writes memory or files, moves things or ends the game.

## The companion socket

Map and tracker apps can show where Link is while
you play. They connect to a second kind of socket that only reads:

- **Companion apps** on the start screen (Savage Wind Configuration) turns it on, on `127.0.0.1:7777`. It opens at once;
  turning it off takes effect the next time Savage Wind starts. It is saved as `companion_apps` in `savagewind.ini`.
- The launch option `SAVAGEWIND_COMPANION=<port>` does the same on another port.

The companion socket runs only the commands with the `CONTROL_READ` flag: `help`, `ping`, `version`, `state`, `pos`,
`camera` and `get`. Everything else, `exit` included, answers `Unknown command`, and developer mode stays off. It listens
on `127.0.0.1` only, refuses HTTP requests like the developer socket, and speaks the same protocol (one line in, one
JSON line out). When `SAVAGEWIND_CONTROL` is set as well, the developer socket is used instead and the companion socket
is not opened.

Give a new command `CONTROL_READ` only when it reads state and nothing else: no memory or file writes, no input, no
movement, nothing that ends or pauses the game.

## ActorMgr

In Savage Wind Configuration, open **General** and set **ActorMgr connection port** to an unused TCP port, for example `17777`, then press **Play**
and load a save. The setting is stored as `actor_mgr_port` in `savagewind.ini`. Its default, `0`, disables ActorMgr.
The game listens on `127.0.0.1` during that play session. The companion and developer sockets can use their own ports.

Open **actor_sender.exe** and enter the launcher's port under **Connection and names**.
A new workspace opens the tutorial on its first card. In an existing workspace,
open **新手教学** in the sidebar to add the tutorial or return to your edited copy.
Open the selected card's **教学** tab for its steps and the result to look for.
Use **执行这张卡片** at the bottom of the chest card, then open the chest in
front of Link to get an apple. In **参数**, select a different item for
`DropActor` and run the card again to see what the new chest contains.

In the second lesson, change the Bokoblin's starting Boko Club (`EquipItem1`)
using the weapon picker. Later lessons cover enemy scanning, fixed-damage
lightning, rain, dense fog, and returning weather and atmosphere to the game.
Use **下一张教学卡** to browse the lessons. Run a card by itself to see its
effect in the game. The deck controls at the top draw N distinct cards or
run every card in list order. The **Adventure** deck also
includes the original apple chest and triple-size Bokoblin presets.

An Actor card stores its Actor ID, count, placement, rotation, scale and up to
16 typed instance parameters. In **参数**, use **粘贴参数** to import one
`Key: Value` per line. A trailing backslash is optional. For example:

```text
ArrowName: FireArrow\
EquipItem1: Weapon_Bow_035\
FortressEatPer: -1\
IsWatchKeeping: true\
RotAngle: 60.0
```

These rows become two strings, an integer, a boolean, and a float. You can
also paste the block into a parameter name or value field. Matching keys
are updated in place and new keys are appended. If a line is invalid, the
editor reports its line number and keeps the card as it was.

Changing `EquipItem1` on the Bokoblin card
changes its weapon. Type an ID directly or open the picker beside the ID field
and search by localized name or ID. It includes the game's item catalog, enemy
names found by range scans and your external names. Each choice shows its Actor
ID, so you can distinguish entries that share a name. Choosing a result fills
the ID and keeps the other card settings.

In the card's **Parameters** tab, a string value also has its own picker.
For a monster's `EquipItem1`, choose a weapon category such as two-handed
weapons, then search for the weapon by name or ID. For a chest's `DropActor`,
search for the item the chest should contain. Selecting a result writes its
Actor ID to that parameter. You can still type the value yourself. Choose
**All** to include manually named custom Actors outside the game's categories.
Both the names you enter and the scanned game names work offline.

Add a lightning card to the same deck to target living enemies around Link.
Each lightning card has its own radius, instant-defeat or fixed-damage mode,
notification and shortcut. Run one card, draw N distinct cards, or run the whole
deck in order. Actor cards submit their spawn counts to the game's creation
queue. Lightning cards hit enemies present when the game processes the strike.
The result reports queued Actors and lightning hits and defeats separately.

Open **Weather deck** in the sidebar to get nine weather cards and three regional
atmosphere cards. Draw one at random, edit the deck or add a weather card to an
existing deck. Weather uses the game's own clear, cloudy, rain, heavy rain, snow,
heavy snow, thunderstorm, thunder rain and sun shower modes. Regional atmospheres
add a depth-dependent sand haze, dense fog or moving heat distortion to the Vulkan
world view before the HUD. Each card changes one of these two settings. For
example, run rain and then dense fog to keep both. When running all cards, the
last weather and the last atmosphere in deck order take effect.

Choose **Restore natural weather** to return weather control to the game, or
**Restore regional atmosphere** to remove the visual effect. The editor also
offers the two weather filters for suppressing rain or thunderstorms. Enable the
card's notification to show a message in the top HUD. `{name}` inserts the
selected option's display name.

On game version 1.9.0 each enabled card can show one native banner at the top
of the HUD after the game accepts at least one Actor. Leave the message empty for
the localized default, enter literal text, or insert `{name}`, `{actor}` and
`{count}` for the display name, Actor ID and accepted count. For example,
`{name} ×{count}` displays the count even when it is one. Turn off the card's
notification to spawn its Actors silently.

The sender keeps its portable data beside `actor_sender.exe`. Copy these files
with the executable to carry the configuration and names to another folder.

| File | Contents |
| --- | --- |
| `decks.json` | Cards, decks, execution modes, keyboard shortcuts, port and tool settings. |
| `actor-names.zh-CN.json` | Names you enter on a card or edit in this UTF-8 JSON file. |
| `actor-names.scanned.json` | Actor IDs and localized names from game catalog reads and enemy scans, plus item categories when supplied by the game. |

The quick picker can search both name files offline after a restart. A manual
name takes display priority and the game's original name remains searchable.
Older name-only caches still work. **Refresh from game** adds the game's
categories to cached items and collects newly discovered names. On the first
portable run, missing deck and manual-name files are imported independently
from the previous user-profile directory. A manual name file can look like this:

```json
{
  "TBox_Field_Iron": "补给宝箱",
  "Enemy_Bokoblin_Junior": "营地守卫"
}
```

On Windows, record a shortcut for a card or for a deck. The deck has one
shortcut. Select the random or all tab to change what that shortcut and the
Execute button do. Selecting a tab saves the choice without running the deck.
If an older deck had two valid shortcuts, the sender keeps its random shortcut.
If it had only a valid run-all shortcut, it keeps it and selects the all tab.
Registered shortcuts work while the game has focus and the sender is running.
F1–F12 are reserved, including combinations with modifiers. Windows also reserves
some shortcuts and allows only one application to register a given combination.

The sender sidebar has expandable groups for decks, game tools and the item
catalog. Open the enemy scanner in **Game tools** to list living enemies in the
loaded world within a three-dimensional radius of Link, sorted by distance in
metres. The lightning tool checks the current positions again when you execute
it. Choose a positive damage amount in game HP or instant defeat. The native
lightning effect is placed at the affected enemy. The reply distinguishes
matched, damaged and defeated enemies. An optional top HUD message accepts
`{matched}`, `{hit}` and `{count}` (defeated).

Open **Item catalog** to read the running game's current text language and
inventory actors. Browse single-handed weapons, two-handed weapons, spears, bows,
arrows, shields, armor or items. Search by name or Actor ID and use a selected
entry as the current card's Actor. Variants sharing a translated name retain
their own Actor IDs. The catalog includes game resources independently of what
Link is currently carrying.

The same ActorMgr port accepts the following one-line UTF-8 queries. Each
returns one JSON line or an `ERROR` line. A strike runs once. If its connection
closes before a reply, check the world before issuing another strike.

```text
SCAN 1 50
STRIKE 1 50 100 @notice=%7Bhit%7D%20hit
STRIKE 1 50 defeat
CATALOG 1 0 0
WEATHER 1 heavy_rain
ATMOSPHERE 1 dense_fog
ATMOSPHERE 1 region
WEATHER 1 game
```

Scan results contain the Actor ID, localized name and distance. Strike results
contain `matched`, `hit` and `killed`. Omitting `@notice` mutes that command.
Catalog responses contain `generation`, `total` and up to 64 `items`. Request the
next page using the returned generation and the number of entries already read.
If the language or game session changes, start a fresh catalog at generation
and offset zero.

`WEATHER 1 <key>` accepts the same keys as the console's `weather` command.
Its reply contains `weather`, `status` and, when available, the game's current
weather in `now`. Status is `applied`, `filter_set`, `cutscene_deferred` or
`released`. `ATMOSPHERE 1 <key>` accepts `sand_dust`, `dense_fog`,
`heat_haze` and `region`. It returns `atmosphere` and `status`, either
`applied` or `released`. Both commands require a playable world and accept
`@notice=<percent-encoded UTF-8>` for an optional top HUD message.

The desktop sender is maintained in the separate `SavageWindActorSender` repository.

Each request is one ASCII line terminated by LF.
The limit is 4096 bytes before LF, including the optional CR. Actor IDs use 1–63 ASCII letters, digits or underscores.
ActorMgr accepts the following field order:

```text
SPAWN 1 <actor> <relative|world> <x> <y> <z> <rx> <ry> <rz> <sx> <sy> <sz> <count>
SPAWN 2 <actor> <relative|world|front> <x> <y> <z> <rx> <ry> <rz> <sx> <sy> <sz> <count> [key=type:value ...]
SPAWN 3 <actor> <relative|world|front> <x> <y> <z> <rx> <ry> <rz> <sx> <sy> <sz> <count> [key=type:value ...] [@notice=text] [@name=text] [@mute=true|false]
```

For example, `SPAWN 1 Item_Fruit_A relative 0 1 2 0 0 0 1 1 1 1` requests one apple a metre above Link and two
metres along the world's +Z axis. `world` uses absolute game coordinates. Rotation is in degrees about X, Y and Z.
Scale is a positive multiplier on each axis (`1 1 1` for original size). Count is 1–32 at the same requested
position. With `front`, X is right, Y is up and Z is forward
from Link, along the camera's horizontal viewing direction at the time of creation. With unit scale the game uses the
Actor's original size. On game version 1.9.0, held weapons inherit their ActorMgr-spawned holder's
scale multiplier. This requires the matching locally generated game library. When upgrading an existing
installation, use the updated generator and let the launcher rebuild the game code.

Use protocol 2 for instance parameters. Each key accepts `string`, `i32`, `float`, `bool` (`true` or `false`) or
`vec3` (three comma-separated numbers). Which keys have an effect depends on the Actor. For example, the chest's
`DropActor` selects its contents and a Bokoblin's `EquipItem1` selects its weapon. To create a chest containing an apple, send this line followed by LF:

```text
SPAWN 2 TBox_Field_Iron front 0 0.2 3 0 0 0 1 1 1 1 DropActor=string:Item_Fruit_A
```

Protocol 3 adds optional notice metadata independently of the Actor parameters. `@notice` is a literal message
or a template with `{name}` (display name), `{actor}` (Actor ID), and `{count}` (the number accepted by the native
creator). Unknown placeholders remain literal. `@name` supplies a display name, preferred to the game's localized
Actor-name lookup and the Actor ID fallback. `@mute=true` suppresses the game notice for this request. Without a
custom message, the existing localized summoning message and count suffix are used. Percent signs are literal text;
custom text is never treated as a printf format. Metadata text uses the same percent-encoded UTF-8 bytes as string
parameters: for example `{name} ×{count}` becomes `%7Bname%7D%20%C3%97%7Bcount%7D`. Notice text may contain up to 511
UTF-8 bytes, and a display name up to 127; both exclude NUL. The complete request still fits the 4096-byte limit.
The HUD shortens expanded banners beyond 511 UTF-16 units with an ellipsis. The Rust sender selects protocol 3 only when notice metadata is set,
and keeps the existing protocol 1/2 messages otherwise. The native HUD plays enabled notices in creation order, keeping later cards in
a host-side backlog while a banner is active; leaving the world or rebooting clears that backlog.

Each request accepts up to 16 distinct keys of 1–47 ASCII letters, digits or underscores. A string can hold up
to 95 UTF-8 bytes. The sender escapes spaces, percent signs and non-ASCII bytes as `%HH` on the wire.
For example, encode the string `two words` as `Label=string:two%20words` in a raw
request. The native parameter buffer holds 192 bytes for the transform and all
parameters together. If a request would exceed the limit and all three rotation
angles are zero, the game can use its initial orientation, saving 21 bytes.
Non-unit scale uses 21 additional bytes. The sender checks the full request
before execution and reports when the selected parameters and transform exceed
the available space.

Read one newline-terminated reply per request. `QUEUED` acknowledges that the game accepted the request into its
queue. Link's update calls the native Actor creator, which can still refuse an unknown Actor ID or an unavailable
resource. The game log records the native creator's decision. A valid request that the game cannot queue gets
`ERROR <reason>`, and the client can keep using the connection. Malformed input receives an error and closes
the connection, discarding any following lines. If the connection is lost before the acknowledgment arrives,
resending can create a duplicate.

## The in-game console

The same commands can be typed in the game: press the key below Esc, left of 1 (`), or the key you bound to Console.
The game gets no input while the console is open. The same key or Esc closes it. Up and Down walk through what you typed,
Tab completes a command, Ctrl+V pastes from the system clipboard, `clear` empties the screen. The console is in English,
like the command names and replies it shows.

It runs the same commands as the socket, with the same rights: a normal start offers only the player safe commands
below, with no socket. Text a command asks to copy (`pos`, `report`) goes to the system clipboard. `exit` closes the
game the way the window's close button does.

## Player safe commands

| command | what it does |
|---|---|
| `help` | the commands you can use |
| `version` | game version, operating system and architecture |
| `report` | one block for an issue: version, graphics card, processor, memory, frame rate, position and every setting (copied to the clipboard in the console) |
| `pos` | Link's position (x, y, z) and stamina, and `place`, a line like `swr:1 x=-1234.56 y=250.00 z=789.01 yaw=90.0 pitch=-10.0 hour=18.50`, to say where a bug is. Yaw and pitch work in any AA mode, the hour when known. An error before a save is loaded |
| `camera` | where the world camera is (`x y z`) and which way it looks (`dx dy dz`, unit vector; `yaw` and `pitch` in degrees: yaw 0 looks along +z and 90 along +x, pitch positive looks up). Read only, works in any AA mode: it uses the renderer's TAA view matrix when there is one, otherwise the game's stored camera. The stored camera reports its stored eye position, which can differ from the drawn one by about two metres; the direction is the same. An error before a world is loaded |
| `get [key]` | the current settings, or one; keys are `Settings` field names, plus `window_size`, `fps` (`fps_limit`), `left_stick_deadzone` and `right_stick_deadzone`. Enum values use lowercase names; values are the configured ones (environment overrides and hardware fallbacks still apply). Read only |
| `state` | frame number, uptime, fps over the last second and the hour of the day (left out before a world exists) |
| `exit` | end the game: the console closes the window the normal way, the socket exits at once |

## Developer commands

Only with `SAVAGEWIND_CONTROL` or `SAVAGEWIND_DEV=1`. Anything that writes memory, moves things or presses buttons is here.
Most of them rely on addresses found in game version 1.9.0 and are untested on other versions.

| command | what it does |
|---|---|
| `ping` | Check that the game answers (data: `pong` = true) |
| `time [freeze \| unfreeze \| set <0-24> \| <0-24>]` | Show the hour of the day. `set <hour>` or just `<hour>` sets it and keeps the clock running or frozen as it was. `freeze` holds the current hour, `unfreeze` continues from it at the normal speed. It writes both `WM_Time` buffers and lifts the early game 11:00 clock cap, without touching the paraglider quest flag. `SAVAGEWIND_TEST_TIME` still holds its configured hour |
| `bloodmoon` | The game's own blood moon (runtime/blood_moon.c, Cheats > Blood moon now): the request waits until play resumes (console and menus closed, no loading screen or cutscene), then the game plays its cutscene and brings back the monsters and materials. An error outside the open world |
| `collectibles` | Cheat. The Korok seeds and shrines found, in all of Hyrule and by region, and the towers activated: the counts Collectible hints on the map uses (data: `state`, `koroks`, `shrines_found`, `shrines_cleared`, `towers`). The first call after a load may say `reading` while the game's files and memory are read (`runtime/collectibles.c`) |
| `rupees [<0-9999> \| lock \| unlock]` | Cheat. Without an argument: whether Infinite rupees is on and the last wallet count read. `<n>` sets the wallet once; `lock` turns on Infinite rupees (the wallet kept at 9999, the same as the overlay's Cheats tab) and `unlock` turns it off. The rupee count is found in the game's memory by a background thread, so the first write takes a few seconds (`runtime/rupees.c`). Like `set`, no settings file is written |
| `weather [game \| no_rain \| no_storms \| clear \| cloudy \| rain \| heavy_rain \| snow \| heavy_snow \| thunderstorm \| thunder_rain \| sun_shower]` | Cheat. Without an argument: the weather setting and, with a world loaded, the weather now. `no_rain` turns any rain into clouds, `no_storms` turns thunderstorms into clouds or rain, a weather type holds it, and `game` gives the weather back to the game. The same as Weather in the overlay's Cheats tab: applied from the next frame, and a cutscene keeps its own weather (`runtime/weather.c`). Like `set`, no settings file is written |
| `shot <file>` | Save a screenshot as PNG, on the machine the game runs on (Vulkan only for now). The file must be a `.png` inside the game's folder: a relative path without `..` |
| `goto <x> <y> <z>` \| `goto <swr:1 line>` \| `goto <place>` | Go to a place from `pos` or `report`: move Link, set the hour of the line (the clock keeps running, or stays frozen if it was) and turn the camera to its yaw and pitch like `look`. Same limits as `teleport`. Or go to a named place: `goto shrine 5`, `goto korok H23`, `goto stable wetland`, `goto tower 7`, `goto hateno`, `goto nearest korok` (see "Named places" below). Link arrives 2 to 3 units above the ground and drops the rest |
| `tp ...` | Same as `goto`, with the same arguments |
| `places [<kind>] [words]` | List the places `goto` knows: without arguments the kinds and how many there are, with a kind (`shrine`, `tower`, `stable`, `village`, `landmark`, `korok`) their numbers and names, and words narrow the list (`places shrine akkala`). Shows 40 at most |
| `teleport <x> <y> <z>` \| `teleport status` \| `teleport forget` | Move Link. Writes the real position, reached through a pointer chain from `PlayerInfo` (found with `mem path`, checked against `pos`). If the chain does not match it falls back to a background search that never blocks a frame; poll `teleport status` (`scanning`, `probing`, `testing`, `verifying`, `settling`, `done`, `failed`). A jump of 300 units or more also holds Link at the target (`settling`) until the game has loaded the map around him: the game pauses the world while it does and loads it with the world's own update, so without the hold a far jump froze the world for good (the hold needs the `tp_gate` patch of the generated game code). Stand still when you start; do not use it while riding, in a cutscene or loading. A target below the ground makes Link fall. `forget` drops the saved address |
| `look <yaw> <pitch>` \| `look status` \| `look stop` | Turn the camera (degrees, either may be `keep`, pitch within -89..89). Writes the camera cells and checks again each frame, because the game moves the eye a little after a write. Without the cells it falls back to the right stick (needs the TAA camera read). Returns at once, poll `look status` (`running`, `done`, `timeout`, `failed`) |
| `fly [on \| off \| toggle \| mode look \| level \| speed <n>]` | Fly mode: Link floats and the controls steer him through the world. Left stick moves along the camera (`mode look`) or the ground (`mode level`), X and B go up and down, left stick press is a 6x boost, the mouse wheel changes the speed. Fall damage cells are kept at his height, so flying down costs nothing. With the endpoint on, the Controls page gets a "Fly mode (test builds)" row (default F7, ini `bind_key_fly`, gamepad `bind_pad_fly`) |
| `cell [<name> [<value>...]]` | List, read or write a named game state cell. A cell is a recipe: a root object, pointer chains found once with `mem path` and a check that tells a right chain from a stale one. Cells: `player.pos`, `player.fall_top`, `player.fall_top2`, `camera.eye`, `camera.target`, `camera.pitch`. A new cell is one entry in `runtime/control_cells.c` |
| `sites` | The known root addresses (`runtime/game_sites.h`) and the value stored at each, as the start for `mem path` |
| `set <key> <value>` | Change a setting in memory. Answers with the new value and `applied: live` or `needs_restart`. Examples: `set upscaler fsr3`, `set antialias taa`, `set vsync off`, `set fps 120`. Enums accept names or indices, booleans on/off, true/false or 1/0. Unavailable backend options are rejected. No settings file is written, but a later menu save may keep the change |
| `frames [seconds]` | Frame intervals of the last seconds (default 5, max 60): count, fps average, frame time average, p50, p95, p99 and max, and the number of frames over 33 and 50 ms. Includes pacing and hitches, not GPU time alone |
| `prof [start \| stop \| toggle \| status \| report]` | The on-demand profiler: records zones, counters, GPU time and stack samples into a capture file, reported with `tools/swprof.py` (see `docs/profiling.md`). `status` shows the state and the last file |
| `sample start <seconds> [interval_us]` \| `sample status` | Windows only: background stack capture, written to `build/samples.txt` (analyse with `tools/profile_samples.py`). Refuses overlapping captures |
| `vkprof` | Only explains how to turn the Vulkan timers on, with `SAVAGEWIND_VK_PROF` at startup, because they cannot be switched safely at runtime |
| `gpuprof` | GPU time per pass, dispatch and copy of the next frame, as `[gpuprof]` lines in the log (the capture `SAVAGEWIND_GPUPROF_AT` takes at a fixed frame). The capture waits for the GPU once, a short hitch. The `prof` command's capture has the same rows in the `gpu` thread |
| `threads` | CPU time used so far (ms) by each guest thread (`guest.<handle>_<entry>`) and by the render threads (`host.render`, the NVN queue thread; `host.recorder` when the recorder runs), with `now_ms` and `presents`. Two calls give each thread's CPU time per frame. Some threads spin while they wait, so CPU time is not work: `tools/perf_routes.py` takes the work share from `sample` |
| `mem regions` | Readable mappings inside the guest window |
| `mem read <addr> <len> [u8\|u16\|u32\|u64\|s32\|f32\|f64\|hex]` | Read 1 to 4096 bytes |
| `mem write <addr> <type> <value>` | Write one numeric value; rejects inaccessible ranges and values outside the type |
| `mem scan <type> <value> [tolerance] [region=..] [from=.. to=..] [resident=1]`, `mem scan status`, `mem rescan <changed\|unchanged\|increased\|decreased\|equal <v>\|near <v> <tol>>`, `mem list [n]`, `mem reset` | Search guest memory for a value on a background thread and narrow the candidates, like a memory scanner. One session is shared by all clients. Poll `mem scan status` |
| `mem path <root> <target> [depth=1..6] [window=16..65528]` | Find how to reach `target` from the object at `root`, as pointer offsets. Poll `mem path status`. Heap addresses move between runs but layouts do not, so a chain found once keeps working |
| `give <actor, part of a name or its pinyin> [count]` | Put an item in the pouch through the game's own item get, on the next frame in play. Not an exact actor: the items whose name, actor or pinyin has that text in them; one is given, several are listed. The pinyin is what the overlay's Search uses, so `give luyu` finds 鲈鱼 in a Chinese game. What went in the pouch is in the log (`[items] <actor>: value <n>, <added> of <asked>`): weapons, bows and shields stop when the player has no free slot |
| `press <button> [frames]`, `hold <button>`, `release [<button>\|all]`, `stick <l\|r> <x> <y> [frames]`, `input` | Scripted controller input, merged with the real one. Buttons: a b x y l r zl zr plus minus up down left right lstick rstick. Sticks run from -1 to 1, positive y is up |

To use `goto` with a line from an issue, run it in developer mode: `swctl goto "swr:1 x=... y=... z=... yaw=... pitch=... hour=..."`.

### Named places

`goto` also takes a kind and a number or a name. It finds a shrine, tower, stable, village, landmark or Korok without looking up any coordinates:

```
swctl goto shrine 5            the shrine with the game's number 5 (Ne'ez Yohma)
swctl goto shrine oman au      by name; apostrophes and capital letters do not matter
swctl goto shrine pushing power   or by the title the game gives the shrine's trial
swctl goto korok H23           a Korok by the game's own id (see below)
swctl goto korok 10            the 10th of 900, in the order `places korok` shows
swctl goto stable 2            the 2nd stable in alphabetical order (East Akkala)
swctl goto tower 7             the game's tower number (7 is Great Plateau Tower)
swctl goto stable wetland      or: swctl goto wetland
swctl goto hateno              names without a kind work when only one place has that name
swctl goto nearest korok       the closest of a kind to where Link is now (works for every kind)
```

If a name matches several places, the reply names them. `places <kind>` prints the numbers and names. What the numbers mean:

- Shrines use the game's own number (`Dungeon005` is shrine 5, 0 to 135; 120 and above are the DLC shrines). That is the number in the game's data and on the ZeldaMods object map, not an order the game shows to players.
- Towers use the game's tower number (1 to 15).
- Stables, villages and landmarks are numbered alphabetically by their English name.
- Koroks have no number in the game. Each one has an id like `H23` (the id the object map uses). `korok 10` counts the 900 in map order: square `A-1`, `A-2` ... then by id. `places korok` shows the order.

The coordinates are the game's world coordinates, the same frame as `pos`. The table is `runtime/control_places_data.inc`, generated by `python3 tools/gen_places.py` (needs network access). Two sources feed it:

- 154 places (120 shrines, all 15 towers, the villages, some stables and landmarks, Hyrule Castle) use the game's own start positions: the `StartPos` entries of `Map/MainField/Static.smubin` in `Bootup.pack`, which is where the game puts Link when he warps there, so it is ground he can stand on. `tools/dump_startpos.py` reads them from your own copy of the game (`python3 tools/dump_startpos.py --pack <Bootup.pack>`) and writes `tools/places_startpos.json`, which holds only coordinates and is checked in.
- 15 more places (14 DLC shrines, the Forgotten Temple) use `tools/places_measured.json`: the height Link really stood at after a `goto` dropped him from the marker position, measured in a running game with `tools/check_places.py` (marker heights were up to 100 units too high there).
- Everything else (the 2 other DLC shrines, the remaining stables and landmarks, all Koroks) uses the data behind the [ZeldaMods object map](https://objmap.zeldamods.org) (extracted from the game files of Breath of the Wild; the map is open source at [zeldamods/objmap](https://github.com/zeldamods/objmap)): the position of the place's marker or of the Korok. Those are not standing spots.

`make test-places` tests the lookup.

`goto` adds a small lift above the table height (1 unit for the places above that stand on ground, 2 for Koroks, 3 for the rest), so Link arrives in the air and drops onto the ground. For 4 seconds after any arrival the fall damage cells follow his height, so a place that is a little too high costs no hearts.

After a far jump the screen can look wrong for a second or two (dark or stale picture, camera low in the grass or inside the terrain): the game pauses the world while it loads the map around the new spot and only then settles the camera. It corrects itself. The camera values (`camera.eye` and the rest) cannot be read yet at that point, so `goto` cannot fix it earlier.

Known crash: the game itself can crash on a loader thread while it builds a model (`access violation: write at 0x8`). It is not caused by `goto`: it also happens on a plain load of a save in the Gerudo desert, about one load in five. The model loader makes a temporary heap from the model's ResourceSizeTable entry and does not check when an allocation in it fails; a few big models (`FldObj_RuinStatueKnight_A-03`) overflow it. Giving every model's entry 64 KB more stopped it in 40 loads in a row. The fix is in PR #524 (`SAVAGEWIND_RSTB_MODEL_KB`); without it, start the game again.

Limits: places that still use marker data can put Link inside a wall, a rock or under the ground, or high above it. Use `pos` afterwards to check where he is. Move him with `teleport` if he is stuck.

`savagewind.log` gets the same line every 30 seconds while Link moves (`[place] swr:1 ...`; none while he stands still), so the log attached to an issue says where its bug happened. `SAVAGEWIND_PLACE_LOG=0` turns these lines off.

## Using swctl

`tools/swctl.py` needs only Python 3.8 or later, with no extra packages.

```
swctl help                 every command with its arguments and a one line description
swctl state                frame number, fps, hour of day, ...
swctl pos                  where Link is
swctl time set 18          set 18:00 (developer)
swctl shot out.png         save a screenshot (developer)
swctl --json state         raw reply, for scripts
swctl --port 7777 ...      other port (default: SAVAGEWIND_CONTROL, else 7777)
swctl --host 127.0.0.1 ... other host (default: 127.0.0.1)
swctl --timeout 5 ...      connect and reply timeout in seconds (default: 5)
swctl --wait 10 state      retry connecting for up to 10 seconds (default: 0)
```

Options go before the command. The default port uses `SAVAGEWIND_CONTROL` only when it is numeric, else 7777.
Ports must be from 1 to 65535. `--wait` retries only connecting, so it never sends a command twice.

Output is plain `key: value` lines, with dotted keys for nested objects and one line per object in a list.
`help` prints an aligned command table. Errors go to stderr. `--json` prints only the original reply line to
stdout, including when the game answers with an error.

Exit code 0 on success, 1 when the game answered with an error, 2 for connection failures, timeouts or invalid
replies. A reply needs its final newline, even if the game closes the connection. With no command, the client
prints usage and suggests `help`.

## Protocol

TCP, text, one request per line, one reply per line, UTF-8, `\n` line ends. Several requests may be sent over one
connection; replies come in the same order.

Request: the command and its arguments separated by spaces. Double quotes keep spaces inside one argument, and
`\"` and `\\` work inside them.

```
get fps
camera
```

Reply: one JSON object.

```
{"ok":true,"data":{"fps":60}}
{"ok":false,"error":"Unknown setting: x"}
```

A command that gives no data answers `{"ok":true,"data":{}}`. Commands run once per presented frame, on the thread
that presents, so they never run in the middle of a frame; a reply can take up to one frame. Unknown commands answer
an error that says so.

Always there: `help` (data: `commands`, a list of `{"name","args","help"}`) and `exit` (ends the game; no data).

## Adding a command

Write a handler in `runtime/control_game.c`, answer with `control_field_*()` for the data and `control_fail()` for an
error, and add it to the table at the bottom with `CONTROL_PLAYER` if it is player safe. `help` and this page pick it up
from there. `control_text()` and `control_copy()` are for front ends that print text or use a clipboard, and are
ignored by the socket.

`make test-control` covers the command layer: who may run what, the queue and the replies.
