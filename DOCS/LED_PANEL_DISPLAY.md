# LED panel display node (node 32)

An RGB LED panel that shows what the microscope is doing: the running experiment, job or
lab-automation step, a workflow, or an advert (logo, website, running text). It is the
FRAME's LED matrix sidecar (FRAME-6212 in the FRAME CAD repository): a HUB75 panel
(Waveshare RGB-Matrix-P3-64x32, 191.8 x 95.8 mm) on the HUB75 socket of an Adafruit Matrix
Portal S3, which is a CANopen slave on the FRAME's bus.

| | |
|---|---|
| Board | Adafruit Matrix Portal S3 (ESP32-S3, 8 MB flash) |
| Env | `UC2_canopen_slave_ledpanel[_release, _debug]`, flag `LEDPANEL_CONTROLLER` |
| Node id | 32 (`CAN_ID_DISPLAY_0`) |
| CAN | 3.3 V transceiver on A4 = GPIO11 (TX), A3 = GPIO10 (RX), 500 kbit/s; with the CAN GPIO board (no XIAO, D0-D1 and D2-D3 bridged): A4 to D2/D3, A3 to D1/D0 |
| Panel | 64 x 32, 1/16 scan, driven by Adafruit Protomatter (pins in the PinConfig) |
| Power | 5 V from a buck on the bus's 12 V; the panel draws about 4 A at full white |
| Sources | `main/src/ledpanel/` (`LedPanel.cpp`, `PanelLogic.h`), tests `test/native/test_ledpanel_logic.cpp` |

## Commands

The panel takes the same command as the status OLED of the CAN HAT master, `/display_act`,
with more keys (it ignores the OLED's `contrast`). Every key is optional; a command
changes only the keys it carries.

On the panel's own USB port:

```json
{"task":"/display_act","display":{"mode":"status","title":"Experiment","status":"Well B3","detail":"Image 38/96","progress":40,"level":"run"},"qid":1}
```

Through the CAN master: the same object with the node at the top level. Without `"node"` the
master's own OLED takes the command, as before.

```json
{"task":"/display_act","node":32,"display":{"status":"Well B4","progress":41},"qid":2}
```

| Key | Value | Kept over a restart |
|---|---|---|
| `mode` | `"advert"`, `"status"`, `"workflow"`, `"test"`, `"off"` | yes |
| `title` | headline, up to 31 characters (status and workflow) | no |
| `status` | main line, up to 63 characters; scrolls when it does not fit | no |
| `detail` | third line, up to 63 characters | no |
| `progress` | 0 … 100, `-1` hides the bar | no |
| `level` | `"info"`, `"run"`, `"ok"`, `"warn"`, `"error"`: colour and word of the tag | no |
| `steps` | workflow steps, up to 16 strings of up to 15 characters | no |
| `step` | index of the current step (0-based), `-1` none | no |
| `brightness` | 0 … 255, default 255 (the current limit below still applies) | yes |
| `idle` | seconds without an update after which status and workflow fall back to the advert; 0 never; default 300 | yes |
| `interleave` | seconds: alternate the status or workflow screen and the advert, each for this long; 0 off (default) | yes |
| `flip` | 0 / 1: turn the picture by 180° | yes |
| `on` | 0 / 1: panel dark / lit | yes |
| `advert` | `{"text": [up to 4 lines], "url": "...", "scenes": [...]}` | yes |
| `name` | the machine's name, up to 31 characters, as on the OLED's title line; shown under the logo in the `"logo"` scene, in place of the first text line (scrolls when longer than 16); `""` shows none | yes |
| `splash` | 1: show the start screen (firmware version) again | — |
| `clear` | 1: empty title, status, detail, steps; hide the bar | — |

Advert scenes, shown in the given order (default all four): `"logo"` (the seven-cube logo in the brand
colours, openUC2, website; below them the machine's `name`, else the first text line), `"cubes"` (the
logo's cubes stacked one by one, then the wordmark types out), `"scope"` (the FRAME from the side
scanning a well plate: light from the arm through the plate, objective and cube column, folded out to
the camera), `"ticker"` (the text lines running across).

Writing a mode, a status, steps or a step counts as an update for `idle`. A `mode` of
`"status"` or `"workflow"` is shown until `idle` runs out without an update; then the advert
runs until the next update.

Reply: `{"qid":N,"success":1}`; through the master `{"node":32,"qid":N,"success":1}`. A
command the node did not take answers `{"node":32,"error":"...","abort":<SDO abort code>,"qid":N}`
(see below); one whose `display` object is longer than 1000 bytes as JSON never leaves the
master (`"error"` and `"length"`).

### Reading the state

On the panel's USB port, `{"task":"/display_get","qid":3}` returns everything:

```json
{"display":{"present":1,"type":"ledpanel","w":64,"h":32,"mode":"status","on":1,"brightness":255,
 "flip":0,"idle":300,"interleave":0,"title":"Experiment","status":"Well B3","detail":"Image 38/96",
 "progress":40,"level":"run","step":-1,"steps":0,"limited":0,"gain":256,"ma":620,
 "idleFallback":0,"updates":12,"rejected":0,"lastRejected":0,
 "advert":{"text":["openUC2 FRAME","Open-source modular microscopy"],"url":"openuc2.com",
 "scenes":["logo","cubes","scope","ticker"]},"name":"","fw":"..."},"qid":3}
```

`ma` is the panel current the firmware estimates for the last frame, `gain` the factor (/256)
it drew the frame with, `limited` 1 while the current limit lowered it. `idleFallback` is 1
while status or workflow ran out of `idle` and the advert runs; `rejected` counts the texts
over CAN that were not a JSON object, `lastRejected` says whether the last one was.

Through the master, `{"task":"/display_get","node":32,"qid":4}` reads the node's state word
(object 0x2A01) and returns its fields:

```json
{"node":32,"display":{"present":1,"type":"ledpanel","mode":"status","brightness":255,"limited":0,
 "idleFallback":0,"lastRejected":0,"updates":12,"state":201457410},"qid":4}
```

`state` is the raw word. A host sees that a command arrived by `updates` going up.

## CANopen objects

| Index | Name | Type | Access | Meaning |
|---|---|---|---|---|
| 0x2A00 | `display_json` | DOMAIN | wo | the `display` object as JSON text, at most 1000 bytes; the node applies it after the last segment |
| 0x2A01 | `display_state` | U32 | ro | state word, below |

State word 0x2A01:

| Bits | Meaning |
|---|---|
| 0–7 | mode: 0 off, 1 advert, 2 status, 3 workflow, 4 test |
| 8–15 | brightness |
| 16 | panel running |
| 17 | current limit active in the last frame |
| 18 | showing the advert because status or workflow ran out of `idle` |
| 19 | the last text over CAN was rejected (not JSON, or not an object) |
| 24–31 | accepted updates, modulo 256 |

The master writes the JSON with one SDO domain download (segmented or block). The node copies
it in the SDO callback into a queue of four texts and parses them in its main loop (every
20 ms), so a slow frame never holds the bus. While four texts wait, the next download aborts
with 0x08000022 ("present device state"); the master tries twice more, 30 ms apart, before it
answers with an error. A text over 1000 bytes is refused with 0x06070012, a node without the
object with 0x06020000, a node that does not answer gives 0x05040000.

Before the write the master reads 0x2A01. A node that never announced itself on the bus, or
did not answer the last request, fails at once with "display node not on the bus" (after one
100 ms read), so an unplugged panel does not hold the master's serial task for the 2 s SDO
timeout of every command. The node counts as present again after its next boot-up message.

## Current limit

The panel follows the light it is asked for: at brightness 255 a full-white frame would draw
about 4 A at 5 V. Each frame the node estimates the current from the frame itself,

```
I = LEDPANEL_FULL_WHITE_MA x mean over pixels of (r + g + b) / (3 x 255) x brightness / 255
```

and, when `I` is above `LEDPANEL_MAX_MA`, draws the frame with the gain that brings it down to
that limit. Text on black draws about 10–30 % of full white and runs at full brightness; a
mostly white frame is dimmed. Both numbers are PinConfig values (defaults 4000 and 3000 mA); set the
limit to what the 5 V supply can give.

## Host side

- UC2-REST: `ESP32.display.panel(node=32)` returns a `LedPanel` (`uc2rest/ledpanel.py`):
  `show_status`, `show_workflow`, `set_step`, `show_advert`, `set_mode`, `set_brightness`,
  `get_state`, `is_present`, and `send` for any object of the table above.
- ImSwitch: `LedPanelController` sends the running experiment, Aufgaben job and SiLA command,
  and the advert while nothing runs; the setup block `ledPanel` names the node, and
  System > LED panel in the web app shows and sets it (ImSwitch `docs/LED_PANEL.md`).

## Safety

The panel is a light source in the user's view but not a hazard; it needs no interlock. With
the default limit it draws at most about 16 W (3 A at 5 V plus the board), without a limit
20 W at full white, from the bus's 12 V through the buck: keep `LEDPANEL_MAX_MA` within the
supply's budget for the whole FRAME.
