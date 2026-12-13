# Daylight

The round EMO-Dot 1.8 has a separate build, USB installation and flash layout. The CoreS3 installation steps below apply only to CoreS3 hardware.

Daylight 0.9.0 is standalone firmware for the M5Stack CoreS3. It runs a 32-app library, exFAT/FAT file management, Wi-Fi, Bluetooth Low Energy and sandboxed SD apps on the ESP32-S3. The Home screen uses the original royal-blue, black, white and yellow bitmap UI.

The firmware build defaults to the **CoreS3 SE (K128-SE)** hardware profile. For another CoreS3 variant, disable `CONFIG_DAYLIGHT_CORES3_SE` in the project configuration before building. `daylightctl status` reports which profile is running.

## Using the device

On the SE, tap the left, middle, or right part of the touch strip below the screen for **Back**, **Home**, or **Switch app**. Hold the left or right part to change speaker volume. A touch while the screen is dim or off wakes it first.

Open **Library → Network → Browser** to read websites over Wi-Fi. Enter a URL or search words in the address bar, tap highlighted links, and swipe to scroll. Tap a picture to open it full screen. Pinch to zoom, double-tap to zoom in, or use **Zoom +** and **Zoom −**. Drag to move around the image. Use **Bookmark** to keep a page’s address and **Save page** to keep its text, links, and images on the SD card. Find both under **My pages**.

Daylight synchronizes UTC when it joins Wi-Fi so it can check HTTPS certificate dates. The local clock and alarms stay on the board's local time. If Internet time is unavailable, `daylightctl tls-clock --set-from-host` supplies UTC from a computer over USB.

- **The scenic Home.** A new device opens on a landscape that fills the screen: mountains under a sky whose sun rises at the left edge at six, stands highest at noon and sets at the right edge at eighteen, with the moon taking the same road through the night. The colours follow the hour, from night through an orange dawn to the blue day and back through dusk. The time, the date and the next focus session are written on the sky, white with a shadow and dark wherever the sun, the moon or a cloud is behind them; tap the time to set the clock and the line beneath to open the Focus timer. Five apps wait along the foot: Focus Timer, Voice Notes, Tasks, Daily Alarm and Files. Swipe left for the shelves, eight apps to a page, every app in the Library and then your pinned SD apps, with **Search apps** beneath them for App Finder. The pages do not go round: before the first and after the last the page gives a little and returns. The radios, the battery and its charge in per cent stay at the top right of every page; tap them, or press the side button, for Quick controls, which also lead to the app switcher. Rest a finger on the sun or the moon and the cat goes for it. Rest a finger anywhere else on a page to choose between this Home and **Cards**, the Home of the clock card and the tiles you arrange, which the rest of this list describes. Cards has the same choice as **Home style** on its last page.
- **Home.** The status line ends with one block of status icons: a plug while power comes in from outside, Wi-Fi, Bluetooth, then the battery with its percentage, and the power source and charging state beneath. The plug is white when a computer is at the other end of the USB cable and light blue when it is only power; on battery its place is empty. A radio's icon is grey when off, light blue when on, yellow while working (searching, joining, visible to phones, or sharing a hotspot) and white when connected. A joined Wi-Fi network lights its dot, then one arc, then both, for the signal. The battery fills with its charge, turns yellow at 20% and below, and carries a bolt while charging. Tap the radio icons to open Bluetooth if it is on, otherwise Wi-Fi Manager. Tap the battery for Quick controls. The same icons sit in the header of every Library app and the Focus timer. A small star twinkles above the pixel landscape. Each frame updates a 12×12 area. On battery, the star slows after 12 seconds of inactivity. It pauses when the display dims, another screen opens, or an alert covers Home.
- **Home pages.** Drag sideways and the page follows your finger, with the neighbouring page sliding in beside it. Keep holding to change direction, then let go: past a fifth of the screen, or with a quick flick, the next page settles into place. Otherwise the page you started on returns. The dots below show where you are. Each page holds four tiles, and the page after the last one has **Edit Home**, **Home style** and **Settings**; from the first page it is one swipe to the right. Resting a finger on a page for a little over half a second opens that page for editing.
- **Text.** Names and text in Western European languages and in Russian, Ukrainian and Belarusian are shown as written: file names, text files, Wi-Fi networks, Bluetooth devices. A character the fonts cannot draw is shown as **?**. The keyboard types English and Russian.
- **Apps wait for you.** Leave Files, a text, Tasks, the calculator or a picture with the side key and it is there as you left it when you open it again: the same folder, the same line, the same page. Back closes an app; so does opening a different one, or the display going dark. The player, the recorder, the timers, the radio apps and card apps close when left, as before.
- **When something goes wrong.** If the processor faults, an assertion fails, a task keeps a processor to itself for ten seconds or the display is stuck for a minute, the device restarts and says so. What happened is kept: `daylightctl crashes` lists the last four with the reason, the app that was open and the chain of calls. After three starts in a row that fail within their first minute, the next start is a safe one: the card, Wi-Fi and the saved Home layout are left out, so the device can be reached and put right.
- **Notices.** News from outside the page you are on appears as one line at the foot of the screen: a card put in or taken out, Wi-Fi or Bluetooth connected or lost, the battery reaching 15% and 5%, and a save or a file job that finished after you left its app. It leaves after about three seconds or when you press anything; a button under it still works. While background work runs for longer than a moment, a short yellow line travels along the top edge.
- **Back.** In any app, drag from the left edge of the screen to the right. A **<** tab comes out under your finger and lights up when you have gone far enough; let go to go Back, or return to the edge to stay.
- **Typing.** Every app uses the same keyboard, which takes the whole screen while you type. A key is typed when you lift your finger, so you can slide to the right key first, or slide up off the keys to cancel. The key under your finger is shown enlarged above it. Hold a key for the small character in its corner: digits on the top row, punctuation below. **Shift** capitalises one letter, and a second tap locks capitals. Hold **Erase** to keep erasing. Drag along the space bar to move the cursor. **123** opens digits and symbols. The globe key changes the letters between English and Russian, and the keyboard opens in the language you used last. Fields that take only a number, an address, a time, a date, a sum or hex digits open a pad with large keys instead. **Cancel** is at the top left and the app's own action (Save, Find, Connect) at the top right.
- **Buttons.** The side **Power** button is Back: a brief press in an app goes back a step, puts the keyboard away, says no to a question on the screen or closes Quick controls, and from an app's first page it takes you Home. On Home it opens **Quick controls**, and a second press closes them. Quick controls also open when you tap the battery readout, hold Back on a detail screen, or open **Settings → System**. Use **− / +** for volume in 10% steps. Restart and Power off ask for confirmation and finish pending note writes. The physical **Reset** button resets immediately. Holding Reset enters the board’s download mode. [M5Stack hardware controls](https://docs.m5stack.com/en/core/CoreS3)
- **App switcher.** Tap the **Daylight** wordmark or open **Quick controls → Switch app**. Tap a name to open it, swipe the names to scroll, or drag a three-line grip to reorder. Hold the grip near the top or bottom to scroll farther. Drop outside the list to cancel. The device remembers the order and volume across restarts. Tap **Library** for all 30 programs or **Recent** for the last four. Opening and dismissing Quick controls preserves the active editor.
- **Clock and daily alarm.** Tap the large clock to enter a four-digit local time. Open **Alarm** to set a daily alert. It sounds and displays a dismissible alert while the device is powered. The hardware RTC keeps time while its backup supply lasts.
- **Focus.** Tap the suggested session once to start it, or open **Focus timer** to choose 5, 25, or 50 minutes. Pause, resume, and reset on the timer screen. Daylight learns which completed durations you use by time of day and suggests a short break after four completions. After a restart it uses the RTC to recover a running countdown. If the RTC has lost time, it restores the saved countdown paused.
- **Voice notes.** Tap **Record** to capture up to 60 seconds of 22.05 kHz mono audio. Tap **Stop** to finish earlier. Browse, play, or delete saved notes. Deletion requires confirmation. An 11 MiB wear-levelled partition holds approximately four full-length recordings. Shorter notes share the same space. The recorder stops before the volume fills. The microphone is active only during recording or a requested audio-path check.
- **Bluetooth.** Open **Library → Network → Bluetooth** to find nearby Bluetooth Low Energy devices, connect to one, read and change its values, follow live updates, pair, and let a phone connect to the CoreS3. Full Bluetooth access takes turns with Wi-Fi. **Use paired BLE** lets you read one already paired device over an encrypted link while Wi-Fi stays connected.
- **Wi-Fi.** Open **Library → Network → Wi-Fi Manager**. **Join + save** keeps a network across restarts, and a device that was on a saved network when it went off rejoins it at the next start, or the strongest other saved network in range. Saved keys are stored unencrypted on the device; **Join once** stores nothing.
- **PIN lock.** Off until you set one: **Settings → PIN lock**, type 4 to 8 digits twice. From then on the device asks for the PIN when it starts, when the display has turned itself off (after five minutes), and when you choose **Lock** in Quick controls. The lock screen shows the time and the battery, and types like the keyboard: a key counts when you lift your finger. Five wrong tries are free; after that each wrong try costs a wait of 30 seconds, then 1, 2, 5 and 15 minutes, and a restart does not shorten it. A ringing alarm can be dismissed without the PIN. To turn the lock off, tap **PIN lock** again and type the PIN. While the device is locked the USB port answers only `status`, `update`, `crashes`, `lock` and `unlock PIN`. The lock keeps out someone holding the device. It does not protect what is stored against someone with a computer: the notes and the settings are not encrypted on this board. A forgotten PIN is removed by erasing the settings over USB, which also forgets every other setting and saved network but keeps the voice notes: `esptool --chip esp32s3 erase-region 0x9000 0x6000`.
- **The cat.** A small pixel cat lives on the first Home page: on the ground of the scenic Home's landscape, where now and then, or when you hold a finger on the sun or the moon, it jumps at it, climbs paw over paw with its back to you and slides off, its claws leaving marks that fade in a few seconds; in Cards, on the clock card. It sits between the time and the mountains, blinks and swishes its tail, and now and then washes, licks its tummy, sharpens its claws on the edge of the card, sneezes, rubs its head on the time, naps, peeks round the edge of the screen, jumps down and walks along the foot of the page, or plays with a ball of yarn. Tap it to pet it; four quick taps and it has had enough; a tap wakes it. Only a touch on the cat itself is the cat's: anywhere else the card opens the Clock as before. When it is hungry, bored or lonely it comes forward, meows once and waits under a yellow **!**, with a line at the foot of the screen; tap it and it gets its bowl, its yarn or a stroke. It asks at most every twenty minutes and never during a Focus session, while an alarm rings, between 22:00 and 07:00 or on a dimmed display, and nothing is lost if you ignore it. About an hour after a meal it leaves a small pile in the corner: tap the pile to clean it up, or it is gone by morning. Its six sounds are quiet recordings of real cats: a kitten's meow, a trill, a purr, a sneeze, kibble being eaten and claws on a chair, never played quite the same way twice. **Settings → Cat** switches the cat, its needs and its sounds (Off, Quiet, Normal) on and off, changes its coat (White, Ginger, Blue) and gives it a name. The cat is on the classic first page only, not on a first page of tiles.
- **Settings.** Open it from Home's last page or the app switcher. Adjust display brightness, switch **Auto dim** and **Stay awake** on or off, and choose the language. Live memory and power readings are in Resource Monitor and Power Monitor. With Auto dim on, the display dims after one minute without a touch and turns off after five; a running focus timer or a recording keeps it at dim. A touch, the power key, an alarm or a finished timer bring it back. With **Stay awake** on as well, the display stays lit for as long as power comes in through USB (a computer or a charger) and dims as usual on battery; it is off until you switch it on. The first touch on a dimmed or dark display only restores the light: it presses nothing and turns no page, wherever it lands.
- **Language.** Open **Settings → Language** and tap **English** or **Русский**. The interface and keyboard change immediately. You can still switch letters on the keyboard at any time. The names of your files, notes and networks stay as you wrote them, and searching and sorting ignore the case of Russian letters as they do of Latin ones. What the USB port prints stays in English, and so do the two pages the device serves to a phone for a file transfer.
- **Updates over Wi-Fi.** **Settings → Update** names the firmware that is installed and where releases come from. **Check** fetches the description of the latest release; when it names another build, **Install** downloads it into the firmware copy that is not running, and **Restart** starts it on the usual 30-second trial. Once after each start, when Wi-Fi is joined, the device also looks by itself: a newer release is offered on Home with **Later** and **Update now**, and Update now downloads it and restarts into it. No image is fetched until you say so. Where releases come from is set once over USB (see Build and install).

Daylight uses ESP-IDF, FreeRTOS, LVGL and a shared LCD/SD bus driver. Voice Notes uses internal flash. The USB tool exports standard WAV files.

## USB companion

Install Python 3 and PySerial. Substitute the CoreS3 serial port for PORT. On macOS, `python3 -m serial.tools.list_ports -v` lists connected devices.

```sh
python3 tools/daylightctl.py --port PORT status
python3 tools/daylightctl.py --port PORT sync-clock            # the computer's date and time; --time HH:MM for the time alone
python3 tools/daylightctl.py --port PORT list
python3 tools/daylightctl.py --port PORT memo-level N0000001.WAV
python3 tools/daylightctl.py --port PORT audio-test
python3 tools/daylightctl.py --port PORT export N0000001.WAV first-note.wav
python3 tools/daylightctl.py --port PORT ble status
python3 tools/daylightctl.py --port PORT screenshot home.png
python3 tools/daylightctl.py --port PORT screenshot calc.png --open 41 --expect build/screenshots/app-041.png --ignore 200,0,120,42
python3 tools/daylightctl.py --port PORT screens build/screenshots --save build/device-screens
python3 tools/daylightctl.py --port PORT perf bench
python3 tools/daylightctl.py --port PORT standby
python3 tools/daylightctl.py --port PORT crashes
python3 tools/daylightctl.py --port PORT update
python3 tools/daylightctl.py --port PORT netupdate check
```

Export checks byte count and CRC32 and protects existing destination files. `memo-level` measures the selected note on the device and reports its duration, peak, and RMS level. `awake` says how Stay awake is set, and `awake on` or `awake off` sets it. `lang` names the language of the screen (`en` or `ru`), and `lang ru` or `lang en` sets it. `home-style` names the Home in use (`scenic` or `cards`), and `home-style cards` or `home-style scenic` chooses it; the device's checks and timings always run on Cards, and put your Home back when they are done. `pmu` reads the power chip's status registers and what pin 0 is doing (the audio clock's pin, which the green light follows). The optional `audio-test` plays two short, quiet tones and listens for each with the onboard microphone. It returns signal measurements and discards the samples.

`screenshot` saves exactly what the panel shows, read back over USB, and with `--expect` compares it pixel for pixel with a picture such as a simulator screenshot; `--ignore X,Y,W,H` leaves out an area that legitimately differs, such as the status icons. `screens` does this for a whole folder: it opens every app that has an `app-NNN.png` there, compares, and prints one line per app, leaving out the right of the header where the status icons are. Screens that show live readings (time, battery, memory, the card, nearby radios) differ by design; the others should be identical. `standby` reports the display state and how often the device has been waking; `standby 20` turns the display off for twenty seconds, and `standby 20 sleep` also lets the processor sleep as it does on battery. `perf` reports frame times and free memory, `perf bench` times eight full redraws and `perf open ID` times building and painting one app. None of them writes anything.

`check keyboard` types on the device through the touch path and `check statusbar` switches each radio on and off and reads back what the status line drew. `check lock` sets a PIN that lives in memory only, lets the display go dark, checks that it comes back locked and that the USB port refuses, types a wrong PIN and the right one, and takes the PIN away again; when you have set a PIN of your own it leaves the lock alone. `check lock hold` leaves the device locked with that PIN, 2580, until `unlock 2580` or a restart, for trying the port against a locked device. None of them writes to the SD card. `lock` says whether a PIN is set and whether the device is locked, `lock now` locks it, and `unlock PIN` opens it. `cat` says how the cat is, `cat do NAME` starts one of its activities (`swish wash tummy eat poop claws peek sneeze rub sleep yarn down`) or makes it ask (`hungry bored lonely`), `cat say NAME` plays one of its sounds (`meow trill purr sneeze crunch scratch`), and `check cat` runs its rules, pets it through the touch path and times its frames without writing anything.

`ble` drives Bluetooth over USB with the same requests as the touch screen: `on`, `off`, `scan`, `near`, `connect N`, `tree`, `open N`, `read N`, `write N TEXT`, `watch N`, `pair`, `show`, `send TEXT` and `status`. With the phone link visible, `python3 tools/ble_link_check.py` connects from a computer the way a phone would and checks the message, live update, battery and device details. `python3 tools/ble_peer.py` turns a Mac into a device for the CoreS3 to connect to. Both need `python3 -m pip install bleak`.

Power readings update every five seconds. **USB** means the power controller sees external input and the CoreS3 detects a connected USB host. A wall charger or other input without a detectable USB host appears as **External**. The battery percentage comes from the onboard fuel gauge.

## Build and install

Install PlatformIO Core and esptool 5. Run `python3 tools/build.py` to compile and package the firmware in `dist/`. The build stages sources in a temporary directory to support workspace paths containing spaces. The locked board dependencies are in `dependencies.lock`.

**Updating an existing Daylight installation** keeps its notes and preferences, and can be taken back:

```sh
python3 tools/daylightctl.py --port PORT update dist/daylight-app.bin
python3 tools/daylightctl.py --port PORT update
python3 tools/daylightctl.py --port PORT update --back
```

The flash holds two copies of the firmware. `update FILE` writes the copy that is not running (about half a minute over USB), the device checks it whole and restarts into it on trial. If the new firmware faults or hangs in its first half minute, the boot loader starts the old copy again; after half a minute the new one confirms itself. `update` alone says which copy runs and what the other holds; `update --back` returns to the other copy when it holds firmware that passed its trial.

**Updating over Wi-Fi.** A release is two files side by side at any HTTP or HTTPS address: `daylight-update.txt`, a few signed lines naming an image (version, build, size, SHA-256), and the image, `daylight-app.bin`.

```sh
python3 tools/release.py keygen                           # once: the signing key and main/update_key.h
python3 tools/release.py publish dist/daylight-app.bin    # sign it and push both files to the updates branch of origin
python3 tools/release.py make dist/daylight-app.bin DIR   # or write both files to DIR, for any web server
python3 tools/release.py look URL --token-file .token     # fetch a release as a device would and check it
python3 tools/daylightctl.py --port PORT netupdate source https://raw.githubusercontent.com/OWNER/REPO/updates/daylight-update.txt
python3 tools/daylightctl.py --port PORT netupdate token --token-file .token
python3 tools/daylightctl.py --port PORT netupdate check
python3 tools/daylightctl.py --port PORT netupdate install
```

The device takes a description only when its signature fits the public key its firmware was built with, hashes the image as it arrives, and chooses it for the next start only when it is the image that was signed. From there the trial and the way back are those of a USB update. So the place the files are kept need not be trusted, only the key. The key is `.update-key.pem` in the project folder, ignored by git like `.token`, so it is in no commit and no clone: keep a copy somewhere safe (`git clean -x` would delete it). Without it no further release can be signed for the devices that carry its public half, and they need one update over USB to firmware built with a new key.

`publish` keeps the `updates` branch at a single commit holding the latest release. For a private GitHub repository use a fine-grained token with read-only **Contents** access to that repository. Set the HTTPS source before supplying the token. Daylight sends the token only to the same HTTPS host and port. Changing or clearing that origin forgets the token. This release also discards legacy tokens that were saved without an origin, so a private update source needs its token entered again once. The device stores it in unencrypted settings memory, which is why it should open only the release repository. `.token` is ignored by git.

After startup, Daylight checks for a release once when it joins Wi-Fi. It downloads the image after you approve the offer. For a different build, the signed release serial must be greater than the newest serial the device has installed over Wi-Fi or matched to its running build. An unpublished USB build has no signed release serial, so a previously unseen release can still be offered alongside it. `netupdate` reports update status. `netupdate reinstall` writes the signed release for the running build into the other slot. An `http://` address works on a home network and is shown as NOT ENCRYPTED.

**Recovering without a running Daylight.** Use the merged `dist/daylight-cores3.bin` at address `0x0` for initial installation when there is no existing flash data to preserve. For an older single-slot Daylight device (notes at `0x410000`), use the migration below. If the layout is unknown, read the existing table before writing anything:

```sh
esptool --chip esp32s3 --port PORT --before usb-reset read-flash 0x8000 0xc00 daylight-partitions.bin
python3 -c 'from pathlib import Path; from tools.two_slots import partitions; print(*partitions(Path("daylight-partitions.bin").read_bytes()), sep="\n")'
```

The following recovery commands require the two-slot Daylight layout with `ota_0` at `0x10000`, `ota_1` at `0x280000`, `otadata` at `0x4f0000` with size `0x2000`, and `notes` at `0x500000`. On that layout the commands replace the first firmware slot and reset the boot selection:

```sh
esptool --chip esp32s3 --port PORT --before usb-reset --after no-reset write-flash 0x10000 dist/daylight-app.bin
esptool --chip esp32s3 --port PORT --before usb-reset erase-region 0x4f0000 0x2000
```

**Migrating a single-slot Daylight device.** Run `python3 tools/two_slots.py --port PORT --build BUILD_DIR`. It backs up the whole flash before checking the old layout, then moves the notes intact and installs the new boot loader, table and firmware. Keep the backup until you have checked the notes on the device.

## Texts and languages

The code says everything in English. A text for the screen is written `tr("Save")`; one that depends on a number, `tr_n(count, "%u file", "%u files")`; one kept in a table or a status and shown later, `N_("Up to date")` where it is written and `tr(text)` where it is shown. Where a word needs its own Russian in one place (a narrow button, another sense), `tr_at("place", "Restart")` asks for it and falls back on the usual one. What goes out over USB, test reports and names that are not Daylight's own are left alone. `main/lang.h` has the rules.

The Russian is in `tools/lang/ru.po`, a gettext file any translation editor opens.

```sh
python3 tools/lang.py --update    # take new texts from the code into ru.po, drop the ones that are gone
python3 tools/lang.py --missing   # list the texts that have no Russian yet
python3 tools/lang.py             # check ru.po (formats, plural forms) and write main/lang_ru.c
```

A text without Russian is shown in English. The simulator's Russian run (`--lang ru`) repeats every test in Russian and writes three lists beside the screenshots: `missing.txt` (texts shown without Russian), `latin.txt` (Latin words left on the screen, to tell technical terms from oversights) and `crowded.txt` (labels that run into their neighbours).

## Desktop simulator and checks

Install CMake, pkg-config, SDL2 development files, libpng, libwebp, and the LVGL 9.4.0 sources. The simulator compiles the same UI, bitmap font, and session logic as the device. Audio and power readings require hardware.

```sh
cmake -S desktop -B build/desktop -DLVGL_DIR=/path/to/lvgl-9.4.0
cmake --build build/desktop -j 8
build/desktop/daylight-sim
build/desktop/daylight-sim --screenshots build/screenshots
build/desktop/daylight-sim --screenshots build/screenshots-ru --lang ru   # the same tests, in Russian
build/desktop/daylight-sim --open 3 2000   # open one app repeatedly, for a profiler
cc -std=c11 -Wall -Wextra -Werror -I main main/model.c tests/model_test.c -o build/model-test
build/model-test
python3 tests/test_daylightctl.py
```

The screenshot run also exercises touch navigation and application controls. The portable model tests cover timer deadlines, alarm dismissal, local habit learning, and clock editing.

Hardware references are the [M5Stack CoreS3 guide](https://docs.m5stack.com/en/core/CoreS3), the [Espressif board support package](https://components.espressif.com/components/espressif/m5stack_core_s3/versions/3.0.2/readme), and [Espressif's LCD revision handling](https://github.com/espressif/esp-bsp/tree/master/bsp/m5stack_core_s3).
