# Serial protocol 3 and this port

What the port is worth today, tried on 2026-12-29 at `635f120c`, and in which order it can take over the firmware
with serial protocol 3 (`feat/protocol-3`, pull request 142). For whoever continues the port.

## What works

- All 20 apps build on GitHub with ESP-IDF 6.1.
- The images have the same partitions as the released ones, and the port reads the node number that the released
  firmware has stored. With app images a board can change to the port and back; the merged image at 0x0 wipes the
  settings, as always.
- They are smaller: the app of a motor board has 457 KB instead of 877 KB, so an update over CAN has to send about
  half. The main board's has 1,174 KB instead of 1,374 KB, and 32 KB more of its data RAM are free at the start.
- In the simulator the main board starts its CAN stack and sees a motor board that runs the port too.

## What is not known

- **Whether it runs on a board.** Every step marked `[HW]` in the list is still open. The simulator cannot replace
  that: its clock is about ten times too slow for tasks that wake up every millisecond, so the main board gets no
  further than its CAN stack. The released main board image does not start there either.

## Put right on the branch `test/port-idf-c`

- **Clock:** the boards ran at 160 MHz. Arduino raised it to 240 MHz at the start, and nothing did that here. Now 240.
- **Flash of the ESP32 boards:** 40 MHz, 80 in the released images. Now 80.
- The build keeps the ELF files. Without them nobody can read a crash.

## Protocol 3 is not in it

The port left `main` on 2026-09-23. Since then protocol 3 and `main` have changed about 17,500 lines of code in `main/` and `lib/`:

| | Files | Changed lines |
|---|---|---|
| new, nothing in the port yet | 36 | 5,300 |
| the port has them as C | 23 | 4,800 |
| the port has them as C++, or under another name | 17 | 5,200 |
| headers of files that both have | 30 | 800 |
| gone in protocol 3 | 6 | 1,400 |

Git cannot merge a file that one side translated and the other side rewrote (`HomeMotor`, `MotorJsonParser`,
`StageScan`, `FocusMotor`, `CANopenModule`, `DeviceRouter`, `SerialProcess`).

## Order that saves the most work

1. **Try the port as it is on two spare boards**, a main board and a motor board, not on a microscope in use: start,
   `/state_get`, a move, a homing, an update over CAN, the gamepad. It speaks the old protocol, so use the web
   flasher and UC2-REST from before 0.3. If the drivers do not hold here, the rest can wait.
2. **Release protocol 3 first**, with the build it has.
3. **Then take from the port its build, `uc2_hal`, the drivers and the board settings, and put the C++ sources of
   protocol 3 into its components as they are**, as C++ like the vendored libraries. Not tried yet. Bringing the
   changes into the C files instead is some 10,000 lines by hand, and nothing on the boards needs it. The
   translation can follow file by file.
4. **The board test decides** (`uc2rest/boardtest.py` in UC2-REST, 22 tests on a real board, 26 s): the port is ready when it gives the
   same answers as the released firmware on the same boards. After that `platformio.ini` can go.

Until step 3 is done, new functions go into `main`, not into the port.
