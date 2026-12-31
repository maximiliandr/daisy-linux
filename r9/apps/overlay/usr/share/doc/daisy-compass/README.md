# Daisy Compass

Daisy Linux R9 for the Xiaomi Mi A2 Lite (daisy). The portrait compass shows magnetic north, field strength in µT and three components along the screen axes. It runs offline. The app can record a two-minute measurement on the phone.

## Calibrate

1. Unplug USB. Stay in one place, away from computers, magnetic cases, speakers, steel furniture and other phones.
2. Hold the phone face up with the USB port toward you. Tap **Calibrate · 60 s**. The three-second countdown gives you time to adjust your grip.
3. Follow the animation. The yellow dots show where to hold the phone. First lift the USB end for a full forward flip. Then lift the right edge for a full sideways roll. Finally turn clockwise with the screen facing up. Each turn takes ten seconds. Repeat the three movements once.
4. Keep turning when the screen faces away. The app stops automatically and compares both halves of the recording. An accepted calibration applies to the current session. On a later launch, tap **Restore calibration** to validate and reuse a previous recording.

The screen animation and CSV samples use the same monotonic clock. The animation demonstrates the requested motion. It does not measure how closely you follow it. If the app reports inadequate movement, try slower, complete rotations on each axis.

## Read the compass

Point the top of the display in the direction of interest. Magnetic north can differ from true north. Teal indicates usable data under the app's checks. Amber indicates an estimate. A dimmed needle with **Paused** holds the last direction during severe interference, excessive tilt or loss of sensor data. Move away from likely magnetic sources and hold the screen level.

If a compatible gyroscope is available, hold the device still for a second or two after opening the app so it can estimate the stationary offset. The gyroscope tracks turns between magnetic readings. The accelerometer supplies the tilt estimate. The dial moves in fractional degrees and the large number shows whole degrees. When the motion stream stops, the display falls back to the magnetic estimate.

Smoothing applies only to the display. Recording keeps the original readings, timestamps and separate trial values. A stable display alone cannot establish absolute heading accuracy. Calibrate on each device and verify the heading again after changing its case, mounting location or nearby electrical equipment.

## Record and review

Tap **Record · 2 min** to create a new CSV file and a JSON summary under `~/Documents/Daisy-Compass`. Use **Stop** twice to end a run early. Incomplete recordings are marked accordingly. Calibration files use the `cal-` prefix. Other measurements use `walk-`. No location, audio, images or network connection are required.
