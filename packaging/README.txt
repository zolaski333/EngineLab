EngineLab
=========

An engine simulator (four-stroke, two-stroke and rotary) whose sound comes from the
simulated gas dynamics, not from samples.

Project page, documentation and issue tracker:
    https://github.com/zolaski333/EngineLab


Getting started
---------------

1. Extract this archive anywhere (keep the folders next to the executable).
2. Windows: run EngineLab.exe. SmartScreen may warn that the publisher is
   unknown, because the executable is not code-signed: choose
   "More info" > "Run anyway".
   Linux: run ./EngineLab from the extracted folder.
3. Pick an engine in the selector at the top of the window.
4. Press A to switch the ignition on (A toggles it), then hold S to crank
   the starter.
5. Throttle: Q (1 %), W (10 %), E (20 %), R (100 %).
   Press D to run the automatic dyno, Tab for the next side-panel tab
   (Dyno, Telemetry, Audio, Diagnostics), P to pause.

All key bindings can be changed from the top bar: the ... menu, Key bindings.
The user guide covers every window: the ... menu, User guide (it is also
docs/user-guide.md in this folder).


What is in this folder
----------------------

EngineLab(.exe)    the application
engines/           the engine catalogue (editable YAML)
parts/             camshafts, exhausts, fuels, gearboxes, vehicles
voicing/           the audio mix, per engine (hot-reloaded YAML)
examples/          example engine files and scripts (.els)
docs/              the user guide
assets/            exhaust impulse responses
tools/             command-line offline audio renderers
*.dll              Microsoft Visual C++ runtime (Windows archive only)


Requirements
------------

Windows 10 or 11, 64-bit; or a 64-bit Linux desktop (built and tested on
Ubuntu 24.04) with ALSA, X11, OpenGL, FreeType and Fontconfig installed --
on Ubuntu or Debian:
    sudo apt install libasound2t64 libfreetype6 libfontconfig1 libx11-6 \
        libxext6 libxinerama1 libxrandr2 libxcursor1 libgl1

The simulation runs in real time on a 6-core desktop CPU for most engines;
large engines (V8, V12) can fall below real time. The realtime factor is shown
in the diagnostics.


License
-------

EngineLab is released under the MIT license (LICENSE.md). Third-party
components and their licenses are listed in THIRD_PARTY_NOTICES.md.
