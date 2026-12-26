# Maitetsu Switch Shell Test

This is the first native-shell device test. It is **not the game yet** and it
does not read `MaitetsuLastRun.dat`. It proves the Switch homebrew shell on
Hieu's OLED emuMMC firmware 23.6.0 / Atmosphere 1.12.3:

- NRO launches from hbmenu/title override.
- GLES presentation works.
- Handheld surface is 1280x720; docked surface is 1920x1080.
- Dock/undock changes surface without restart.
- Joy-Con / Pro Controller buttons and left stick are received.
- Touch/mouse pointer is received.
- Sleep/wake pause/resume does not crash.
- Log is written to `sdmc:/Maitetsu/switch.log`.

## Install

Copy the `.nro` to:

```text
sdmc:/switch/MaitetsuSwitchShellTest.nro
```

Launch it from hbmenu. For realistic memory behaviour use title override
(hold R while launching an installed title) rather than applet-mode hbmenu,
although this shell test is small.

Keep emuMMC offline or blocked from Nintendo services during tests.

## What to check

1. Handheld: purple/blue screen, white border touches all four edges.
2. Docked: background turns darker blue, white border still touches all
   four edges on the TV. This is the 1080p surface test.
3. Undock/redock: screen recovers without crash or black screen.
4. Press A/B/X/Y: four blocks near the bottom light up green/red/blue/yellow.
5. Move left stick: orange block moves.
6. Touch screen in handheld: green bar/crosshair follows finger.
7. Sleep and wake: screen returns, controls still work.
8. Exit with Home/close from hbmenu flow; then check
   `sdmc:/Maitetsu/switch.log` exists.

Report back: handheld ok/fail, docked 1080p ok/fail, dock/undock ok/fail,
buttons/stick/touch ok/fail, sleep/wake ok/fail, and any crash/black screen.
A photo of docked TV and handheld screen is enough; do not send logs with
personal paths unless asked.
