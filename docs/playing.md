# Playing SSX 3

[Home](../README.md) · [Build](building.md) · [Performance](release-status.md)

Click **Play SSX 3** to start the audio device. Press **Enter**, **Options** on DualSense or
**Menu** on Xbox at the title screen. Choose a profile or follow the memory-card prompts. The player
skips the opening logos and movies.

## Controls

These actions assume the game’s **Default** controller setting. To check it, go to **Select
Character → Options → Controller Settings**. Use **J** to open Options there. **Pro** changes some
steering and spin actions while keeping the button bindings below.

| Action                  | Keyboard              | DualSense   | Xbox        |
| ----------------------- | --------------------- | ----------- | ----------- |
| Steer and adjust in air | W A S D               | Left stick  | Left stick  |
| Prewind and spin        | Arrow keys            | D-pad       | D-pad       |
| Crouch, jump or confirm | Space, K or Z         | Cross       | A           |
| Back                    | I                     | Triangle    | Y           |
| Boost                   | J                     | Square      | X           |
| Circle button           | L or X                | Circle      | B           |
| Shoulder grabs          | Q / E                 | L1 / R1     | LB / RB     |
| Trigger grabs           | 1 / 3                 | L2 / R2     | LT / RT     |
| Stick clicks            | 2 / 4                 | L3 / R3     | LS / RS     |
| Right stick             | T F G H               | Right stick | Right stick |
| Start                   | Enter or numpad Enter | Options     | Menu        |
| Select                  | Backspace             | Create      | View        |

Hold the jump button to crouch and release it at the lip of a jump. Use the shoulder buttons in the
air to grab. Boost consumes adrenaline.

### Keyboard and touch

WASD and the arrow keys work independently. Opposite directions on one stick cancel out. Keyboard
positions follow the
[PCSX2 layout](https://github.com/PCSX2/pcsx2/blob/master/pcsx2/Input/InputManager.cpp), with Space
added for jump and confirm.

On a touch device, the D-pad sits to the right of the stick. Use **Hide controls** to make room for
the game when using a controller. To inspect the touch layout on desktop, open
[the local player with touch controls](http://127.0.0.1:8620/?touch).

### Gamepads

1. Pair the controller in your device settings or connect it by USB.
2. Focus the game tab and press a face button. Check the connection status in **Options**.
3. For a second player, connect another standard gamepad and press a button on it.

Keyboard and touch inputs share player one with the first controller. Both sticks and analog
triggers are supported. The inner 6% of each stick axis stays neutral to reduce drift. Vibration
depends on the browser and controller.

### Player shortcuts

| Action                             | Shortcut                           |
| ---------------------------------- | ---------------------------------- |
| Pause or resume the browser player | Escape                             |
| Close an open Options panel        | Escape                             |
| Toggle fullscreen                  | Alt+Enter or double-click the game |
| Resume after switching tabs        | Click **Resume**                   |

The browser may use the first Escape press to leave fullscreen. Use the in-game Start button to
access game menus.

## Move a career

Browser storage belongs to one browser profile and origin. Changing the hostname, protocol or port
can give you a different memory card.

1. Save in **Mcomm → Options → Save game** or use **Save Game** at the lodge.
2. Wait for the save to finish. In the player, choose **Options → Export card**. Keep the downloaded
   `.ps2` file.
3. On the destination, export its existing card if you want to keep it. **Import card replaces the
   entire card in slot 1.**
4. Choose **Options → Import card**, select your file and confirm. After the reload, load your
   career in the game.

If storage fails, use **Export memory card** when offered before closing the tab. Only one tab can
write to the same card at a time.

## Picture and sound

Start with **Native resolution** and **Performance**. Resolution, aspect ratio and visual effects
are under **Options**. Save your game first. Changing a setting reloads the page after saving the
card.

- **Performance** skips cinematics when the game permits it and disables lens flares.
- **Original** restores flares and manual cinematic skipping. Both settings skip the opening
  sequence.
- **2×** and **3×** increase rendering work. Choose **4:3** or **16:9** separately.

## Troubleshooting

| Symptom                        | What to check                                                                                                                                                                         |
| ------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| No compatible graphics adapter | Enable hardware acceleration and check that the browser exposes WebGPU to workers. There is no WebGL fallback.                                                                        |
| Shared memory unavailable      | Use the [local server](building.md#first-build) or a [private HTTPS host](building.md#private-hosting) with isolation headers. Opening the HTML file directly bypasses those headers. |
| No sound after switching tabs  | Return to the tab, click **Resume** and check that the tab is unmuted.                                                                                                                |
| Controller missing             | Focus the tab, press a face button and check browser permissions. Disconnect duplicate virtual controllers if a single pad appears twice.                                             |
| Unexpectedly empty card        | Check the browser profile and exact address, including the port, before importing a backup.                                                                                           |
| Stuttering                     | Return to native resolution and Performance, close competing GPU workloads and check the [known limits](release-status.md).                                                           |

For diagnosis, append `?debug` to the player URL. The overlay reports frame timing and audio
reserve. It adds overhead, so close it before measuring performance.
