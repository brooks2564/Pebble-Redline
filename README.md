# Redline

![Redline](screenshots/banner.png)

A racing-style watchface with a working GPS speedometer for the Pebble Round 2 (gabbro, 260x260 round, 64 colors).

It uses only the phone's GPS, so it works while Google Maps (or any other navigation app) is running. It does not read anything from Google Maps.

## Look

White dial, 0-120 mph, red band from 100 mph, red needle, black center hub and a mechanical-style odometer at the bottom.

| Parked | Drive mode |
|---|---|
| ![Parked](screenshot_gabbro.png) | ![Drive mode](drive_gabbro.png) |

## How it works

**Parked** - time, date, battery shown as a fuel gauge (E to F) and today's steps on the odometer. GPS is off.

**Drive mode** - flick your wrist twice, 0.3 to 2.5 seconds apart. The watch vibrates and tells the phone to start GPS. The needle and center show speed in mph, and the odometer shows trip miles (tenths on the red drum).

- Flicks are ignored while driving, so road bumps can't turn it off.
- The phone repeats the speed about every 4 seconds even if it hasn't changed. After about 10 seconds with no data the watch shows `--` and `NO GPS`.
- If the phone gives no speed, it is calculated from distance moved.
- It parks itself after 5 minutes below 3 mph or with no signal, and turns GPS off.
- Leave the watchface mid-drive and return within 10 minutes and the drive and trip resume.

## Battery

- GPS runs only in drive mode.
- The tick timer is `MINUTE_UNIT` only.
- The animation timer runs only while the needle is moving.
- No floating point in the watch code.

## Build and install

    pebble build
    pebble install --emulator gabbro      # look at it first
    pebble install --phone <phone IP>     # then the watch

Or import into CloudPebble: https://cloudpebble.repebble.com/ide/import/github/brooks2564/Pebble-Redline

The Pebble phone app needs location set to "Allow all the time", with precise location on.

## Settings

Full scale, redline, flick timing and the idle timeout are `#define`s at the top of `src/c/main.c`.

| Define | Default | Meaning |
|---|---|---|
| `MAX_MPH` | 120 | Full scale of the dial |
| `REDLINE_MPH` | 100 | Start of the red band |
| `PARK_AFTER_S` | 300 | Idle seconds before it parks itself |
| `STALE_AFTER_S` | 10 | Seconds without data before `--` |
| `FLICK_MIN_MS` / `FLICK_MAX_MS` | 300 / 2500 | Window for the second flick |
| `FRAME_MS` | 50 | Needle animation frame time (raise it if the needle is jerky) |

## Files

- `src/c/main.c` - watch code: drawing, needle animation, drive mode
- `src/pkjs/index.js` - phone code: GPS, speed, trip distance
- `package.json` - gabbro only; location and health capabilities; message keys `SPEED`, `TRIP`, `DRIVE`, `READY`

## Real-world checks

- Does `NO GPS` appear when stopped at a light? Some phones pause GPS updates when still.
- Is the needle smooth? If not, raise `FRAME_MS`.
- Are the double flicks reliable without setting off by accident?
