# Pebble IV Infusion Timer

A vitals-check timer watchapp for the **Pebble Time 2** (basalt platform), written in C for the Pebble SDK (Rebble-era toolchain).

Written by a registered nurse to time vitals checks on infusion patients: the watch vibrates when the next check is due, so you keep hands free and eyes on the ward.

The app displays as **"Vitals Timer"** on the watch and in the phone's app list.

## Alert schedule

Starting a session arms alerts at these offsets from session start:

| Check | Due at |
|-------|--------|
| 1 | 15 min |
| 2 | 30 min |
| 3 | 45 min |
| 4 | 75 min |
| 5 | 105 min |
| 6+ | every 60 min thereafter (165, 225, 315, ...) |

The session continues hourly until reset. If you'd rather have *gaps between checks* of 15/30/45/75/105 min, change `FIRST_TARGET_MIN` in `src/vitals_timer.c` to the cumulative values `{ 15, 45, 90, 165, 270 }`.

## Background operation

Pebble OS has no true background execution - watchapps are terminated when you exit them. This app achieves uninterrupted timing the same way the built-in alarm clock does:

- The session is **anchored to the wall clock**, not an incremented counter, so closing the app never interrupts or drifts the schedule.
- Session state is **persisted** on every button action and at exit, and restored on relaunch.
- A **wakeup** is scheduled for the next due check. The OS relaunches the app at that moment even if you've returned to your watchface, and the alert fires immediately.
- If a check came due while the watch was off, the app lands directly in the (overdue) ALERT state on relaunch and buzzes.
- A paused session stays paused while the app is closed: pause time does not count against the schedule.

Because the session survives exit, **pressing BACK does not cancel the timer** - it just leaves the app. Hold DOWN for a full reset.

## Controls

| Button | Action |
|--------|--------|
| SELECT (short) | Start / pause / resume; during an alert, acknowledges and continues to next check |
| UP (short) | "Check done early" - jump ahead to the next scheduled check |
| DOWN (hold) | Full session reset |
| BACK | Leave the app (session keeps running) |

While an alert is outstanding the screen turns red, shows how overdue the check is, and the watch re-buzzes every 10 seconds until acknowledged - deliberately naggy, because a missed vitals check is clinically worse than an annoying watch.

The main screen also shows total elapsed session time, so late documentation is easier.

## Build

Requires the Pebble SDK and the `pebble` command-line tool. On modern Linux (e.g. Arch/Garuda) the easiest route is [uv](https://docs.astral.sh/uv/):

```sh
sudo pacman -S uv nodejs libpng
uv tool install pebble-tool --python 3.13
fish_add_path ~/.local/bin   # or add to PATH for your shell

pebble sdk install latest
pebble build
```

This produces the `.pbw` package in the project's `build/` directory.

## Install

### Emulator (test first)

```sh
sudo pacman -S qemu-system-arm   # if the emulator needs it
pebble install --emulator basalt
```

### Real watch

Either enable **Developer Connection** in the phone-side Pebble app and run:

```sh
pebble install --phone <phone-ip>
```

or copy the built `.pbw` to your phone and open it with the Pebble app, which sideloads it to the watch over Bluetooth.

## Compatibility

Targets `basalt` (Pebble Time / Time 2 rectangular hardware). The wakeup-service API used for background alerts is available on all SDK 3+ platforms (aplite, basalt, chalk, dinky, emery), so adding other platforms to `package.json` should work; the red alert background simply degrades to a 1-bit inverted display on aplite.

## License

MIT - do what you like, no warranty expressed or implied. This is a convenience timer, not a medical device, and it does not replace clinical judgment or your facility's protocols.
