# Serial protocol 3

How a host (UC2-REST, or your own program) talks to a UC2 board over its serial port.
UC2-REST speaks it for you; `tools/flash_frame.py` and this page are for everybody else.

![Six exchanges on one sheet: connect, move, stop, refused, scan, event](serial_protocol.svg)

## Lines

- In both directions: one JSON object per line. A release image sends nothing else on the port; a
  debug image prints log lines in between, which do not start with `{`.
- The speed is `BAUDRATE` in the `PinConfig.h` of the board: 921600 on a CAN master, 115200 on most
  others. A line is at most 8 KB.
- Every request has a `task` and a `qid`: a positive number that you count up and do not use twice.
- A line that is no JSON object is dropped and counted (`dropped` in `/state_get`).

```json
{"task": "/state_get", "qid": 1}
```

## Reply, end, event

The board sends three kinds of line. One key tells them apart.

| Kind | Has | When |
|---|---|---|
| reply | `qid`, `ok` | exactly one per request, as soon as it is checked |
| end | `qid`, `end` | exactly one per accepted request that takes time: a move, a jog, homing, a scan |
| event | `event`, no `qid` | something you did not ask for |

- The reply comes before the end. Neither is ever dropped. The end can come right after the reply: a
  move of length 0 is over at once.
- The board answers one request after the other, in the order they came. Only the bus scan, which takes
  about a second, lets later requests pass, so that a Stop does not wait for it.
- `"ok": 1` comes with the data you asked for. `"ok": 0` means that nothing was done; it comes with
  `error`, one of the words below, and a `message` for people.
- An event is dropped when the host reads too slowly. The next one then has `lost`, the number of
  events that are missing before it.

| `error` | Means |
|---|---|
| `bad_request` | the request makes no sense as it is |
| `unknown_task` | this image has no such command |
| `busy` | not now: a scan or an update runs, or too many requests wait |
| `limit` | an end switch locks this direction |
| `unreachable` | the board on the CAN bus that does this did not answer, or its firmware does not fit |
| `estop` | the emergency stop is pressed |

`/ota_start` (an update over CAN) has words of its own and is followed by raw bytes instead of lines:
`main/src/canopen/OtaBinaryReceive.h`.

## The first request

```json
{"task": "/state_get", "qid": 1}
{"qid": 1, "ok": 1, "uc2": 3, "firmware": "v2026.2.0-4-g1a2b3c4-t20270105101500",
 "image": "esp32_UC2_canopen_master_release.bin", "board": "UC2_canopen_master",
 "role": "master", "node": 1, "node_default": 1, "mac": "AA:BB:CC:DD:EE:FF",
 "uptime": 12, "heap": 143200, "dropped": 0}
```

`uc2` is the number of the protocol, `UC2_PROTOCOL` in `main/src/serial/Protocol.h`. Go on only when
it is the number your program was written for. It goes up with every change that an older host or an
older board on the bus would get wrong.

A board that answers with lines like `++` and `--` has a firmware from before protocol 3 and needs a
new one.

The master and the boards on its CAN bus must have the same number. The bus scan
`{"task": "/can_act", "qid": 2, "scan": true}` names it for every node (`uc2`; 1 = older than the
number itself, 0 or missing = no answer). The master moves no motor of a node with another number, but it can
update it.

## Motion

Axes are called by `stepperid`: A 0, X 1, Y 2, Z 3. A position is always steps of one axis, counted
by its motor board, and always absolute.

### Move, jog, stop: `/motor_act`

```json
{"task": "/motor_act", "qid": 5, "motor": {"steppers": [
  {"stepperid": 1, "position": 1000, "speed": 20000, "acceleration": 100000},
  {"stepperid": 2, "position": 0, "speed": 20000}]}}
{"qid": 5, "ok": 1}
{"qid": 5, "end": "reached", "steppers": [
  {"stepperid": 1, "position": 1000, "end": "reached"},
  {"stepperid": 2, "position": 0, "end": "reached"}]}
```

| Entry of `steppers` | Does |
|---|---|
| `position`, `speed` | goes there. `speed` in steps/s, above 0 |
| `isforever: 1`, `speed` | jog: turns until it is stopped. The sign of `speed` is the direction |
| `isStop: 1` | stops |
| `acceleration` | steps/s², without it as in the command before |

- Several axes in one request start together. The request ends when all of them are over.
- `end` of the request is `reached` when all axes arrived, else the word of the first axis that did not.
- A Stop is never refused for a limit, a scan or the emergency stop. Its reply comes when the axes
  stand and has their positions; the moves it ended get their own `end` `stopped`.
- A Stop and a move do not go into one request, nor the same axis twice.

| `end` | Means |
|---|---|
| `reached` | at the target; homing: home |
| `stopped` | by a Stop |
| `limit` | an end switch closed. It locks its side: the axis goes away from it, or home, but not on |
| `replaced` | a newer command took this axis over |
| `timeout` | homing found no end switch in the time you gave |
| `error` | it did not get there, or the motor board stopped answering for 3 s |

The board has no time limit of its own on a move.

**The gamepad.** It cannot take an axis that you move, and moves nothing at all during a scan or while
you have set `"joysticklock": 1`. A stick that was held meanwhile has to be let go once. The lock is for
the gamepad at this board; a board that sends on the CAN bus itself (USB gamepad, PTZ keyboard, dial)
still replaces your command.

**Pause.** Send a Stop, and later the same move again: a `position` is absolute, so it goes on to the
same place.

### Home: `/home_act`

```json
{"task": "/home_act", "qid": 8, "home": {"steppers": [
  {"stepperid": 1, "speed": 20000, "direction": -1, "timeout": 20000,
   "endstoppolarity": 1, "endoffset": 0, "hardhome": 0}]}}
```

The axis drives to its end switch, off it, and calls that place 0. Then it goes to `endoffset`, which
must point away from the switch. `direction` is the side of the switch, `timeout` in ms.
`endstoppolarity` is the level of the pressed switch; without it the stored one is used. `hardhome`
squares up an axis with two motors at the mechanical stop first.

### Where the axes are: `/motor_get`

```json
{"qid": 7, "ok": 1, "scan": 0, "steppers": [
  {"stepperid": 1, "position": 123456, "moving": 0, "homed": 1, "limit": 0, "fresh": 1}]}
```

One entry per axis that this board can move. `position` is `null` until the motor board has reported
once. `moving`: the motor turns or a command is open. `homed`: since the motor board started.
`limit`: the side an end switch locks, -1, 0 or +1. `fresh: 0`: the motor board has not reported for
2 s. `scan`: a scan runs. On the USB port of a motor board each entry also has the values of its
encoder.

To follow a move, ask as often as you need it: an axis that moves reports every 10 ms, and the answer
takes about 15 ms. The board sends no positions of a move by itself.

### Settings, also `/motor_act`

They can stand in a request of their own or next to a motion.

| Key | Sets |
|---|---|
| `"isen": 1` | the drivers of the motors on or off |
| `"isenauto": 1` | drivers off while the motor stands |
| `"hardlimits": {"steppers": [{"stepperid": 1, "enabled": 1, "polarity": 1}]}` | the end switches of an axis. `polarity` is the level of the pressed switch; without it the level stays |
| `"hardlimits": {"steppers": [{"stepperid": 1, "clear": 1}]}` | frees a locked side |
| `"joysticklock": 1` | the gamepad moves nothing, until `0` or a restart |
| `"joystickdir": {"steppers": [{"stepperid": 1, "inverted": 1}]}` | the direction for the gamepad |
| `"speedmult": {"steppers": [{"stepperid": 1, "multiplier": 75}]}` | the speed for the gamepad |
| `"setpos": {"steppers": [{"stepperid": 1, "posval": 0}]}` | the number of the present position. Only on the port of the board that has the motor |
| `"setdir": {"steppers": [{"stepperid": 1, "dir": 1}]}` | turns the axis round. Only there too |

The closed loop of an axis with an encoder is set in its entry of `steppers`: `axismode`,
`axisreset`, `calibrate`, and `closedloop` for one move (`main/src/motor/MotorJsonParser.h`).

## Scans

Two scans run on the board itself, with the camera on its trigger pin. Both are started with
`/motor_act`, and their parameters are described where they are read:

| Key | Does | Parameters |
|---|---|---|
| `stagescan` | goes from place to place and takes pictures with each light | `main/src/motor/StageScan.h` |
| `strobesweep` | takes pictures with short flashes while an axis moves | `main/src/motor/StrobeSweep.h` |

```json
{"task": "/motor_act", "qid": 9, "stagescan": {"xStart": 1000, "yStart": 2000, "xStep": 500,
  "yStep": 500, "nX": 3, "nY": 3, "speed": 20000, "acceleration": 100000, "tPre": 50, "tTrig": 1,
  "tPost": 50, "illumination": [0, 100, 0, 0, 0]}}
{"qid": 9, "ok": 1}
{"event": "cam", "frame": 0}
{"qid": 9, "end": "reached", "frames": 9, "steppers": [{"stepperid": 1, "position": 2000}]}
```

- One scan at a time. While it runs, everything that would move an axis is refused with `busy`,
  another scan too.
- A Stop for one of its axes stops the scan, and so does `{"stagescan": {"stopped": 1}}`. All its axes
  stand when the reply comes; the scan ends with `stopped`.
- The scan ends at the first move that does not arrive, with the word of that move and a `message`
  where there is one. It takes no picture there. `frames` is the number of pictures triggered.
- `{"stagescan": {"paused": 1}}` lets it wait before its next move, with the lights off, and
  `{"paused": 0}` go on. A `nonstop` scan waits at the end of a row.
- A light that does not switch ends the scan with `error`; the `message` says which.
- A camera without a trigger cable: with `"hostTrigger": 1` the host triggers it when `cam` comes, then
  sends `{"task": "/motor_act", "stagescan": {"triggered": 0}}` with the number of the frame. The stage
  stands and the light is on until then, and `tPost` begins. After 5 s without it the scan ends with
  `error`.
- A start that is left out is where the axis stands. 0 is the position 0.
- A focus stack is a stage scan with `nZ` and `zStep`, and without `nX` and `nY`.

## Events

| `event` | Fields | When |
|---|---|---|
| `start` | | the board has started and takes requests |
| `position` | `stepperid`, `position` | an axis came to rest that the host did not move: the gamepad did. Also the first report of an axis after its motor board or this board has started |
| `estop` | `active` | the emergency stop of this board |
| `gpio` | `node`, `estop`, `trip`, … | an input of the GPIO node changed |
| `cam` | `frame` | a stage scan triggered the camera, or the host should now |
| `sweep` | `n`, `x` | a strobe sweep: numbers of its pictures and the position of each |
| `axis` | `axis`, `fault`, `posErrSteps`, … | a fault of an axis with an encoder; over CAN also the `node` |
| `encoder`, `calibration`, `encoder_table` | | the closed loop, when asked for |
| `laser`, `led` | `LASERid`, `LASERval`; `state` | the gamepad switched a light |
| `message` | `key`, `data` | a button of the gamepad: 1 triangle, 2 cross, 3 circle, 4 square |
| `ptz`, `ptz_raw`, `ptz_frame` | | the PTZ keyboard |
| `temperature` | `what`, `state`, `meanC`, `maxC` | the illumination board gets hot, or is cool again |

## On the CAN bus

For people who work on the firmware; a host does not see this.

- The master writes the values of a command to the motor board (objects 0x2000 to 0x2015), then an id
  from 16 to 254 (0x200F), then the command word (0x2003) or the homing command (0x2010).
- The motor board reports position, status and the id of the command they belong to in one frame, when
  something changes and at least once a second. The bits of the status are in
  `main/src/motor/MotionReport.h`.
- The master ends a request when a report has the id of its command and says that it is over. Id 0 is
  a command of somebody else (dial, PTZ or gamepad bridge), 255 a board that has started again.
- `main/src/motor/Motion.cpp` runs all this, `MotionRequests.h` keeps the open requests and is tested
  on the host (`test/native/run.sh`).
