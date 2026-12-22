# a88: user guide (bench team, version 0.2)

a88 updates, backs up and restores the iCON Artist 88X's firmware. It
covers both the keyboard's own USB connection and the J6 debug header,
reached through an ESP32 board used as a wireless probe. It comes as a
window (Start menu → **a88**) and as a command-line tool (Start menu →
**a88 command prompt**). Both do the same things, and the window runs the
command-line tool underneath.

## The window

- **Overview:** the keyboard on USB, its backups, the state its newest
  backup shows and the J6 moves allowed from it, and the probe and
  hotspot. "Refresh" only reads; nothing is sent to a device.
- **USB, Probe, J6:** one button per action.
  - Before anything is sent, a dialog shows what a88 will do (its own
    words) and, for J6 writes and ESP32 flashing, a checklist. "Confirm
    and run" stays disabled until every item is ticked.
  - Every device action runs detached: closing the window does not stop
    it, and reopening a88 follows it again.
  - Only one device action can run at a time; a88 refuses a second one.
- **J6 writes:** "Plan: …" does the checks and the dry run and shows the
  plan. "Write this plan" writes it. If a write stops part way, the J6
  card offers "recover after the failed write".
- **Runs:** every past and running action, with its result.
- **Activity (bottom):** everything a88 reports, as it happens.

## The rules that keep the keyboard safe

a88 enforces these. Please know them anyway.

1. **a88 never touches the chip's protection settings.** It never writes
   the user system data, never sets or clears read protection (FAP), never
   uses erase/program protection (EPP) or sLib, and never mass-erases.
   These settings can lock you out of the chip or brick it for good. No
   a88 command can reach them, and a88 refuses to write to a chip that has
   any of them switched on.
2. **On the ESP32 probe, a88 never writes eFuses** (secure boot, flash
   encryption): those are permanent.
3. **Back up first.** a88 refuses a J6 write unless the keyboard's
   current contents are saved in its store. "Restore stock" writes back
   *this keyboard's own* vendor backup, never another keyboard's.
4. **Every command that sends anything to a device needs `--go`.**
   Without it, a88 explains and stops.
5. **The USB update path cannot reach the bootloader.** The bootloader
   (`0x08000000`–`0x08005FFF`) changes only over J6.
6. **Wiring and power order for J6** (`a88 probe wiring`):
   - J6 hole 3 to GND (connect this one first), hole 4 to D13, hole 5 to
     D14.
   - Hole 1 to D26 (reset) only for J6 writes. **Never wire hole 2**: it
     is the keyboard's 3.3 V.
   - Power the keyboard first, then the ESP32. Switch the ESP32 off before
     the keyboard. Never leave the ESP32 wired to an unpowered keyboard.
   - Power-cycle the keyboard after a probe session.
7. **Long writes run detached** (`a88 run …`), so closing the window cannot
   interrupt them. A real J6 write runs only this way.

## Install

Run `a88-0.1.0-setup.exe`. It installs for the current user, with no
administrator rights, into `%LOCALAPPDATA%\Programs\a88`, and adds "a88
command prompt" to the Start menu. Or unzip `a88-0.1.0-win64.zip`
anywhere.

- **Your data** (backups, logs, plans) lives in `%LOCALAPPDATA%\a88`.
  Uninstalling never removes it.
- `a88 version` shows the build. a88 checks every bundled file against
  its recorded hash at each start, and refuses to run if anything was
  changed.

## Over USB (no probe needed)

| Command | What it does |
|---|---|
| `a88 units list` | keyboards seen on USB, and those with backups |
| `a88 usb ports` | the keyboard's MIDI ports and mode (sends nothing) |
| `a88 usb probe --go` | asks the firmware version |
| `a88 usb flash IMAGE --go` | installs firmware through the vendor update method (what iMap does), with stock or ours |
| `a88 usb enter --go` / `a88 usb leave --expect 1.07 --go` | into / out of update mode |
| `a88 loader info\|enter\|reset --go` | our bootloader: its slots and journal |
| `a88 loader flash IMAGE [--raw] --go` | our bootloader: install into slot B, check, then swap |
| `a88 loader swap-back --go` | swap back to the previous firmware (slot B) |

Close iMap first. Only one Artist 88X may be connected.

## The probe (ESP32 + Wi-Fi)

1. `a88 probe hotspot status`, then if needed `a88 probe hotspot setup
   --go`. This sets the PC's mobile hotspot to SSID `DAP`, password
   `12345678`, 2.4 GHz, after saving your own settings.
   `a88 probe hotspot restore --go` puts yours back. The probe password is
   public, so turn the hotspot off after a session.
2. **A new or unknown ESP32 board**, connected by USB and **not wired to
   the keyboard**:
   - `a88 probe esp info --go` identifies it;
   - `a88 probe esp backup --go` saves its flash;
   - `a88 probe esp flash --go --unwired` installs the probe firmware
     (wireless-esp8266-dap v0.5.0), after a backup, and reads it back.

   Only the classic ESP32 is supported. A failed write can always be
   repeated: the ESP32's loader is in ROM.
3. `a88 probe find` finds the powered probe on the hotspot and shows its
   address and MAC.

## Over J6

Start with `a88 j6 status --addr IP`. It reads the chip identity, its
protection state and its serial, and writes nothing. Then:

| Step | Command |
|---|---|
| Back up (reads only; reset wire not needed) | `a88 run j6 backup --addr IP`, then `a88 wait RUN` |
| Compare with the backup | `a88 j6 compare --addr IP` |
| List backups and the state each shows | `a88 j6 backups SERIAL` |
| Install our bootloader + firmware (from the vendor state) | `a88 run j6 plan install --addr IP --go --wired`, then `a88 run j6 write PLAN --addr IP --go --wired` |
| Restore stock (from our bootloader, or a broken state) | `a88 run j6 plan restore-stock --addr IP --go --wired [--from BACKUP]`, then `a88 run j6 write PLAN …` |

- **How a write works:**
  - `plan` reads the chip's protection, works out its state, does a dry
    run (connect under reset, read, nothing written) and checks it against
    the backup;
  - `write` checks again, writes, then reads the whole chip back and
    compares.
  - Each plan is used once. After a write: ESP32 off, power-cycle the
    keyboard, then `a88 usb probe --go`.
- **States:** V is the vendor bootloader, U is our bootloader, X is
  anything else.
  - From V: install.
  - From U or X: restore-stock.
  - With protection set: nothing that writes, and no unlock.

**If a write stops part way,** a88 tells you whether anything was erased.
Do **not** power-cycle and do **not** disconnect the ESP32. Then run:

    a88 run j6 plan restore-stock --recover --addr IP --go --wired
    a88 run j6 write <that plan> --addr IP --go --wired

That is the recovery rehearsed on the bench.

**A backup made outside a88** (for example an older J6 read) can be
added with `a88 j6 import FLASH USD --serial S --taken YYYYmmdd-HHMMSS`.
It is accepted only if its settings and user system data match a backup
a88 made of that keyboard. A restore uses it only when named with
`--from`.

## For the GUI and scripts

`--json` prints one event per line: `info`, `step`, `progress`, `warn`,
`result`, `error`. `a88 run …` starts a detached run; `a88 wait RUN`
follows it.

## Troubleshooting

| Symptom | Likely cause |
|---|---|
| `reset halt` timed out in a plan | the reset wire (hole 1 to D26) is not connected |
| no probe found | the ESP32 is not powered, or the hotspot is off or set to another SSID |
| "exactly one Artist 88X" | more than one keyboard is plugged in, or none |
| "this installation is damaged or changed" | a bundled file was altered: reinstall |
| J6 writes slower than expected | the Wi-Fi link; the write still checks every byte |
