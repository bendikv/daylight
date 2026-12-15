<h1 align="center">
  <a href="https://github.com/bendikv/daylight/releases/download/film-good-company/Daylight-Good-Company.mp4">
    <picture>
      <source media="(prefers-reduced-motion: reduce)" srcset="docs/media/good-company-banner.png">
      <img src="docs/media/good-company.gif" width="100%" alt="Daylight — two cats at sunset. Watch Good Company, a 48-second film.">
    </picture>
  </a>
</h1>

**Daylight 0.9.0** is standalone ESP32-S3 firmware for the **M5Stack CoreS3 SE** and the round **EMO-Dot 1.8**. A pixel cat lives on your clock. Both devices have **32 built-in apps**, from Focus Timer and Voice Notes to a web reader and an SD file manager. Swipe left from Home once for **[10 games](#games)**, then again for **[two pages of Anti-stress toys](#anti-stress)**. Eight games support [two nearby cats](#play-together).

**Good Company** (48 s, 1080p, stereo) · [Widescreen](https://github.com/bendikv/daylight/releases/download/film-good-company/Daylight-Good-Company.mp4) · [Vertical](https://github.com/bendikv/daylight/releases/download/film-good-company/Daylight-Good-Company-Vertical.mp4)

[Earlier film · *Still Awake?*](docs/media/daylight.mp4) · [App gallery](docs/media/apps.png) · [Hardware](#choose-your-device) · [Build](#build-and-update) · [Try the simulator](#try-the-simulator)

<p align="center">
  <a href="docs/media/scenic.png"><img src="docs/media/scenic.png" width="34%" alt="CoreS3 Scenic Home at sunset with the cat and five app shortcuts"></a>
  <a href="docs/media/cards.png"><img src="docs/media/cards.png" width="34%" alt="CoreS3 Cards showing tasks, packing, alarms and voice memos"></a>
  <a href="docs/media/play.png"><img src="docs/media/play.png" width="26%" alt="EMO-Dot with the cat peeking out of a box above the care buttons"></a>
</p>

## Choose your device

**CoreS3 SE · 320 × 240**<br>
The default K128-SE build supports USB and signed Wi-Fi updates with rollback. The [landscape preview](https://github.com/bendikv/daylight/releases/tag/cores3-se-0.9.0-7f2f6596) is available over USB for existing dual-slot installations. This preview has passed simulator checks. Hardware checks are pending. For another CoreS3 variant, add `CONFIG_DAYLIGHT_CORES3_SE=n` to [sdkconfig.defaults](sdkconfig.defaults) before building. [Partition layout](partitions.csv)

**EMO-Dot 1.8 · 360 × 360**<br>
The [Wi-Fi update preview](https://github.com/bendikv/daylight/releases/tag/emodot-0.9.0-4730c4cf) supports the ST77916 display and single-touch CST816S controller. Existing single-slot Daylight installations need [one USB setup](#emo-dot-wi-fi-updates). Hardware testing is pending. Other boards sold as EchoEar can use different wiring. [Partition layout](boards/emodot/partitions.csv)

**Keep a verified backup before changing the flash layout.** The boards use different firmware.

## What to try first

- **Pet the cat.** Hold the sun or moon to send the cat climbing. Stroke the cat, hold for a chin rub or tap **Play**. Try [Cat studio](#cat-studio) or [invite another cat](#cat-visits). During Focus and from 22:00 to 07:00, the cat only makes sounds when you interact with it.
- **Make Home yours.** Hold an empty patch of sky and choose **Cards**. Arrange ten widgets and app shortcuts, four per page.
- **Work offline.** Set a timer, record a voice note or teach Voice Shortcuts a phrase with three examples. The interface and keyboard support English and Russian.
- **Read and share.** Save a page with its images for offline reading. Transfer a file to a phone over a local hotspot or read a Bluetooth LE sensor.
- **Run a WebAssembly app.** Copy the [Pocket Counter folder](examples/sd-counter/DAYLIGHT/APPS/org.example.counter) into `/DAYLIGHT/APPS/` on your card. Mount it in **SD Manager**. In **SD App Library**, choose **Pocket Counter → Run once**. Tap **Count** to increment the number. The runtime supports one number and a button.

## CoreS3 SE in landscape

On Scenic Home, the five buttons care for your cat. Swipe past Games and Anti-stress for apps. Turning the cat off in Settings restores the five app shortcuts. Cards keeps your saved widgets and page order.

<p align="center">
  <img src="docs/media/cores3-visits-care.png" width="32%" alt="Two cats sharing Scenic Home with the five care buttons">
  <img src="docs/media/cores3-game-page.png" width="32%" alt="Ten game covers in two rows">
  <img src="docs/media/cores3-fidget-page.png" width="32%" alt="Six Anti-stress toys in two rows">
  <img src="docs/media/cores3-game-play-6.png" width="32%" alt="Fish Flight uses the full width">
  <img src="docs/media/cores3-game-play-3.png" width="32%" alt="Bounce keeps its round playfield with score and lives on either side">
  <img src="docs/media/cores3-fidget-1.png" width="32%" alt="Five playable strings with side controls">
</p>

[Watch the landscape simulator](docs/media/cores3.mp4?raw=true) · 35 seconds, with Bounce, the original six toys and a gold touch marker.

## Games

Swipe left once from **Scenic** or **Cards** Home. Choose a cover to see the controls. The first four games offer **Free play** and a scored **Challenge**. All ten work offline.

[![Ten games running in the round simulator, in launcher order](docs/media/games.png)](docs/media/games.mp4?raw=true)

[Watch the 32-second EMO-Dot preview](docs/media/games.mp4?raw=true) · [See the Games page](docs/media/games-home.png)

| Game | First move |
| --- | --- |
| Bubble Pop | Sweep across the bubbles. In Challenge, catch the stars before their rings fade. |
| Star Wink | Tug an eye to catch stars. Try rubbing a cheek or tapping the mouth. |
| Bounce | Flick the ball around the rim. Aim for the moving gold arc. |
| Magnet | Pull the pearl between magnets. In Challenge, trace each link once. |
| Paw Echo | Repeat the lit pads. Every fourth round plays in reverse. |
| Fish Flight | Drag up and down to steer the cat through 25 gates. Collect fish in a row. |
| Yarn Bloom | Slide the paddle to bounce yarn through five flower gardens. |
| Circuit | Tap wires to rotate them until every tile has power. |
| Parcel Cat | Tap to walk and swipe to push parcels onto stars. Undo a push if you get stuck. |
| Star Forge | Slide equal gems together along a clear row or column. Two threes make a star. |

Tap **Ⅱ** to pause, then **Back** to return to Games. A small pause mark on a cover means you can resume until the next restart. Best scores are saved on the device. Finishing a round with points counts as play for the cat when needs are enabled.

### Play together

On **both devices**, open the same game and tap **Versus 2P**. The cats find each other over ESP-NOW. Tap **Ready** on each screen for a three-second countdown. No account, router or pairing code is needed. Your score is mint and your rival’s is pink.

<p align="center">
  <img src="docs/media/versus.png" width="30%" alt="Bounce lobby showing the two cats and where to place this device">
  <img src="docs/media/volley.png" width="30%" alt="The left cat is ready to serve the glowing ball to the right">
  <img src="docs/media/flight.png" width="30%" alt="Fish Flight with two cats and a shared race clock">
</p>

- **Bounce** · Place the screens side by side as shown. Flick the ball toward the other cat. Swipe it back before it escapes. First to five wins.
- **Bubble Pop** and **Fish Flight** · Race for points over 30 seconds with the same targets or course.
- **Paw Echo** and **Yarn Bloom** · Score as much as you can in 45 seconds. In Yarn Bloom, every second flower hit sends thorns to the other garden.
- **Circuit**, **Star Forge** and **Parcel Cat** · Both cats get the same puzzle and a minute to solve it. Finish first in Circuit or Star Forge. In Parcel Cat, aim for the fewest pushes, then the fastest time.

**Pause** stops both games. **Leave** ends the match and preserves your solo round. **Rematch** starts another search. Star Wink and Magnet are solo games.

Use compatible versions of Daylight and the correct firmware for each board. If discovery stalls, close Bluetooth or a hotspot. Two cats joined to Wi-Fi on different channels can meet by turning Wi-Fi off on one. Versus temporarily starts the radio when needed. Game packets include the outfit and game state. A matched lobby shares your optional cat nickname before you tap **Ready**. Clear **Settings → Cat → Name** to hide it. Discovery broadcasts do not include the nickname. Nearby game traffic is unencrypted.

### Anti-stress

Swipe left **twice** from Scenic or Cards Home for the original six toys. Swipe once more for **page 2**. Tap a tile to start. A drag that starts in the play area stays with the toy. Exiting brings you back to the page you opened it from.

<p align="center">
  <img src="docs/media/anti-stress-home-2.png" width="34%" alt="EMO-Dot with eight Anti-stress tiles on page two">
  <img src="docs/media/cores3-fidget-page-2.png" width="45%" alt="CoreS3 SE with Spinner, Cradle, Pool, Glass, Spark, Timer, Hatch and Wink">
</p>

- **CoreS3 SE** · Use the lower arrows to switch toys. Tap **?** for help or the upper-left arrow to return.
- **EMO-Dot** · Tap the small blue bar at the bottom to return, or swipe along it to switch toys.

[**Watch the toys and a first visit**](docs/media/touch.mp4?raw=true) (55 s) · [**Hear all six friends**](docs/media/voices.mp4?raw=true) (11 s) · [All 14 toys](docs/media/anti-stress-all.png)

The clips use the EMO-Dot simulator with sound. The gold dot shows where a finger touches the screen. [Earlier clips of page 1](docs/media/anti-stress.mp4?raw=true) and [page 2](docs/media/anti-stress-2.mp4?raw=true) show the other gestures.

<p align="center">
  <img src="docs/media/ink.png" width="28%" alt="A cat traced in three neon colors in Glass">
  <img src="docs/media/cores3-hatch.png" width="38%" alt="A bunny and the Home cat on CoreS3 SE">
  <img src="docs/media/emodot-hatch.png" width="28%" alt="A frog and the Home cat on EMO-Dot">
</p>

**Hatch** offers one egg per local calendar day. A new egg appears at midnight. Sync the clock if the date is missing. Your collection stays in the device’s internal settings, including friends you found in earlier builds. Tap **Friends** and choose a portrait to hear its call.

With the cat enabled on **Scenic Home**, a new friend comes to say hello. Collected friends occasionally return one at a time during the day. Your cat either watches or gives chase. Tap the friend to hear it. Automatic greetings stay silent during Focus and from 22:00 to 07:00. Cat sounds set to **Off** mute taps too.

**Glass → Draw** opens a neon sketchpad. Tap **Trace** to cycle through a cat, a fish and a blank canvas. Pick a color, erase, or undo and redo the last stroke or clear. You can switch back to Glass and keep your drawing until you leave the toy or switch to another one.

| Tile | What to try |
| --- | --- |
| Strings | Bend a string and let go, or strum across all five in either direction. |
| Cat Orbit | Tap to jump your own cat over the poop piles. Tap again after a stumble to restart. |
| Zipper | Pull the slider up or down. Tap the track to jump to a tooth. |
| Glow Ball | Fling the ball and listen for the wall knock. Harder impacts squash the ball and sound stronger. |
| Bubbles | Sweep across the wrap to pop each pocket. Watch it spring back after about three seconds. |
| Ring Maze | Hold a finger ahead of the marble. Follow the gold dots through the next opening. |
| Spinner | Flick a blade in either direction. Touch the hub to brake. |
| Cradle | Pull and release the outer ball to swing one, or the second ball to swing two. Catch them in motion. |
| Pool | Tap a target to shoot or drag back from the coral ball and release. The dotted guide shows the shot. |
| Glass | Crack the pane with six touches or tap Draw to sketch on it. |
| Spark | Flick the lid up, swipe down to light, then drag the flame sideways. Tap the open lid to close. |
| Timer | Tap the title and digits to set the split-flap countdown. Tap Start, then the digits to pause or resume. Skip previews the finish. Keep it open to count. |
| Hatch | Tap or rub today’s egg. Tap Friends to revisit your collection of six. |
| Wink | Jump into Star Wink free play. Tug an eye, rub a cheek or tap the mouth. |

All toys run offline. Switching toys resets the current activity but keeps your Hatch collection. Use Focus Timer for a countdown that continues in the background. Sounds follow **Settings → Cat**. On CoreS3 SE, control Glow Ball and Ring Maze by touch. EMO-Dot also supports tilt when a motion sensor is detected. Tilt direction and speaker response still need checking on hardware.

### Cat studio

Open **Settings → Cat → Appearance**. Choose one of nine outfits in **Sets**, or use **Surprise me**. Under **Fur**, **Face** and **Gear**, mix colors, patterns, markings, eyes, nose and ears, cheek details, hats, collars and accent colors.

<p align="center">
  <img src="docs/media/cat-studio.png" width="34%" alt="Cat studio showing a ginger tabby with a blue crown and bow tie">
  <img src="docs/media/cat-outfits.png" width="34%" alt="Nine preset outfits with Midnight selected">
</p>

Under **Gear**, tap **Clear gear** to take off both accessories, or pick **None** in just **Hat** or **Collar**. Tap **Save** to keep your changes.

Tap **Pose** to preview sitting, walking, sleeping or hanging. **Done** returns to the editor. **Save** keeps the look on this cat across restarts. **Cancel** leaves the original intact. The same outfit follows [all 42 poses](docs/media/cat-poses.png) on Home and appears in games and the Versus lobby.

[![The same crowned tabby walking, playing and sleeping](docs/media/cat-activities.png)](docs/media/cat-poses.png)

### Cat visits

On both devices, open **Settings → Cat → Visits → Link cats**. This introduces one nearby friend, starts a visit and turns on occasional visits. Leave both screens awake on the first Home page with the cats visible.

<p align="center">
  <img src="docs/media/visits-invite.png" width="24%" alt="Sixth Home button with a heart envelope beside Nap">
  <img src="docs/media/visits-ask.png" width="24%" alt="An invitation showing the other cat, Decline and Allow">
  <img src="docs/media/visits-care.png" width="24%" alt="The visiting cat eats as its host sleeps under the gold selection arrow">
  <img src="docs/media/visits-bell.png" width="24%" alt="Gold bell on the visiting cat’s own screen">
</p>

- **Invite a friend.** The sixth button on Scenic Home appears when your friend is available. Tap **Invite**. The other owner has 20 seconds to tap **Allow** or **Decline**. No answer keeps their cat at home.
- **Send your cat.** Tap **Visit now** under Visits or let the cats take turns automatically. When both stay available, they try every 5–9 minutes. On a desk, use **Stay awake** if Auto dim would interrupt.
- **Care for either cat.** The cats pass yarn. Tap a cat to send hearts and select it. Use **Feed**, **Play**, **Pet**, **Brush** or **Nap** for the cat under the gold arrow. Tap **Nap** again to wake just that cat. The visitor’s owner sees an activity icon. Ring **Call home** to bring the visitor back. Visits last up to 30 seconds and end if either cat leaves Home, the screen dims or the connection drops.

**After a meal.** The cat usually heads for the corner about 90 seconds after you serve food. Expect a pile within two minutes, even when the screen dims. Tap the rising wisps or the pile to clean it up. A restart cancels a pending meal timer.

**Visiting at the time?** With both devices updated, the guest leaves a pile at the host’s place. On Scenic Home, the guest uses the left corner and the resident uses the right. Clean them separately during the visit or after the guest goes home. Any piles left overnight disappear in the morning.

[Watch both displays](docs/media/cat-care.mp4?raw=true) · Simulator footage skips the wait after feeding and shows a simulated guest arrival.

Switch **Visits** off to stop visits and hide Invite. **Unlink** forgets the friend on this device. Like Versus, visits use unencrypted ESP-NOW and can activate the radio even with Wi-Fi disconnected. Only link with someone nearby you know. Footsteps follow the cat’s walk and respect quiet hours, Focus and the cat’s sound level.

## Build and update

Use Git, Python 3.10+, PlatformIO Core, esptool 5 and PySerial. Run the command for your board from the repository root. Both commands only build files.

| Target | Build | Application |
| --- | --- | --- |
| CoreS3 SE | `python3 tools/build.py` | `dist/daylight-app.bin` |
| EMO-Dot 1.8 | `python3 tools/build_emodot.py` | `dist/emodot/daylight-emodot.bin` |

**CoreS3 SE.** For an existing Daylight installation, replace `PORT` with the device port and run `python3 tools/daylightctl.py --port PORT update`. If both `ota_0` and `ota_1` appear, append `dist/daylight-app.bin` to install into the spare slot. After the restart, wait 30 seconds and check for `state=confirmed`. Reserve the merged `dist/daylight-cores3.bin` for blank 16 MiB boards. It overwrites the bootloader and partition table.

**Wi-Fi updates on CoreS3 SE.** To switch a two-slot installation to the [public update feed](https://raw.githubusercontent.com/bendikv/daylight/updates/daylight-update.txt), connect USB once and replace `PORT` with the serial port. The first command clears any saved update token and replaces the update source. Connect the device to Wi-Fi for the second command. It checks for an update without installing it.

```sh
python3 tools/daylightctl.py --port PORT netupdate source official
python3 tools/daylightctl.py --port PORT netupdate check
```

### EMO-Dot Wi-Fi updates

Daylight checks the [signed EMO-Dot feed](https://raw.githubusercontent.com/bendikv/daylight/emodot-updates/daylight-update.txt) on the first Wi-Fi connection after startup and every **six hours**. A missed check runs when Wi-Fi returns. No account or token is needed.

<p align="center">
  <img src="docs/media/emodot-update.png" width="240" alt="Simulator showing a Wi-Fi update with Later and Update now buttons"><br>
  <sub>Simulator example with a sample version and download size</sub>
</p>

- **Update now** downloads to the spare slot, verifies the signed release and restarts the device. Keep it on power through the 30-second trial. A reset before confirmation lets the bootloader return to the previous app.
- **Later** defers that build for six hours. The prompt waits for an idle Home screen and stays out of Focus, visits and alarms.
- **Settings → Update** lets you check manually, start or cancel a download and restart when ready. Connect external power or charge to at least 30% before installing.

#### One-time USB setup

**Preview, awaiting hardware testing.** This installer is for the known 1.8.8 bootloader and [single-slot Daylight layout](boards/emodot/legacy.csv) on a 16 MiB EMO-Dot with 8 MiB PSRAM. It refuses factory firmware and already converted devices.

1. Download the source for the [matching release](https://github.com/bendikv/daylight/releases/tag/emodot-0.9.0-4730c4cf). Put `daylight-emodot.bin` and `daylight-update.txt` together in a folder named `release` under the unpacked source.
2. Use Python 3.10+, OpenSSL and esptool 5. Connect one cat by USB. From the source root, replace `PORT` with its serial port and run the check. It restarts the cat, verifies the device layout and saves a private 16 MiB backup under `backups/`. It leaves flash unchanged.

   ```sh
   python3 -m pip install 'esptool>=5,<6'
   python3 tools/migrate_emodot.py --port PORT release
   ```

3. After a successful check, keep power and USB connected and run the installer. It repeats the backup, verifies the new app and boot records, then switches the partition table last. It preserves the bootloader, previous Daylight app, settings and notes. An interruption during the table write can require USB recovery.

   ```sh
   python3 tools/migrate_emodot.py --port PORT --install release
   ```

4. Wait for the installer to confirm the new build on `ota_0`. If verification fails, keep the backup and follow the diagnostic message. Never flash the app at a fixed address over an existing installation.

## Try the simulator

Run the same LVGL interface on your computer without flashing a board. Install CMake 3.20+, a C++17 toolchain, pkg-config, SDL2, libpng, libwebp and the LVGL 9.4.0 sources. Outside macOS, install OpenSSL development files too. Replace the example path with the folder containing `lvgl.h`.

```sh
cmake -S desktop -B build/sim \
  -DLVGL_DIR=/path/to/lvgl-9.4.0
cmake --build build/sim --parallel
build/sim/daylight-sim
```

Run `build/sim/daylight-sim --screenshots build/screens` to exercise touch navigation and export the screens. For EMO-Dot, configure a separate build with `-DDAYLIGHT_EMODOT=ON`. The round simulator accepts mouse drags across the glass and clicks on the rim controls. On either target, the screenshot command exercises all ten games, eight simulated matches and both Anti-stress pages in Scenic and Cards. Look for `game-page.png` and `fidget-page-2.png` on CoreS3 SE, or `games.png` and `fidgets.png` on EMO-Dot. Run `python3 -m unittest discover -s tests` for the game rules and host tests.

[USB companion](tools/daylightctl.py) · [Sample app](examples/sd-counter/) · [Cat sound credits](LICENSES/cat-sounds.md)

*Good Company* combines 3D product models, original pixel animation and footage from the Daylight simulators. Two simulator instances play the same Bounce match. The music is *Two Little Suns*. The screenshots use sample data.
