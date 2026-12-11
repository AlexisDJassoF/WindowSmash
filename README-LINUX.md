# WindowSmash on Linux

The same recompiled game as the Windows build, as a native x86-64 Linux program. It is
**experimental**.

- The renderer is still the Direct3D 11 one, running on Vulkan through **DXVK**.
- Shaders are compiled by **vkd3d-shader** when they aren't already in the shader cache. The
  cache from the Windows build comes with this folder.
- The window, controllers and sound use **SDL2**.

The game version is the one of the game tree it was built from: the main one, or a version
folder made by `tools/update.py` (for example 13.0.5). `dump/port.txt` says which.

> [!IMPORTANT]
> This folder holds the game's code and data. It's for your own machines, not for sharing.

## Contents

- [What you need](#what-you-need)
- [Setting up](#setting-up)
- [In a VMware virtual machine](#in-a-vmware-virtual-machine)
- [Controls](#controls)
- [Settings](#settings)
- [Mods](#mods)
- [Other launchers](#other-launchers)
- [Saves](#saves)
- [If something goes wrong](#if-something-goes-wrong)
- [Building it](#building-it)

## What you need

| | Requirement |
| :--- | :--- |
| **Linux** | 64-bit, with glibc 2.35 or newer: Ubuntu 22.04 or later, Debian 12 or later, Fedora 36 or later. |
| **Processor** | One with AVX2 (Intel Haswell / AMD Excavator or newer). Virtual machines normally pass it through. |
| **Graphics** | A Vulkan driver. Mesa's (`mesa-vulkan-drivers`) covers AMD, Intel and, without a GPU, the software renderer *lavapipe*. NVIDIA needs its proprietary driver. |
| **Memory** | About 6 GB for the game on top of the desktop, so 12 GB or more for the whole machine is comfortable. |
| **Game data** | The files the Windows build reads its RomFS from (its `romfs.cfg`): one NCA or RomFS image, or for a version folder, the base game's file and the update's `romfs_patch.bin`. |

## Setting up

Every command below runs in a terminal **inside this folder**. To open one, open the folder in
your file manager, right-click an empty area, and choose **Open in Terminal**. Paste a command
with <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>V</kbd> and press <kbd>Enter</kbd>.

1. **Copy this folder (`ssbu-linux`) to the Linux machine.** If you have `ssbu-linux.tar`, unpack
   it there instead, because the tar keeps the programs executable:

   ```bash
   tar xf ssbu-linux.tar
   ```

   Copying the folder also works: the launchers fix the permissions.

2. **Install what the game needs from the system** (SDL2, Vulkan, zenity):

   ```bash
   bash install-deps.sh
   ```

3. **Make the game data reachable.** The game reads its RomFS in place, without extracting
   anything. For a version folder, the layer map `dump/modules/romfs.layers`, which comes with
   this folder, pieces it together from two files. Either:

   - copy those files into `ssbu-linux/game/`, or
   - in a **VMware** virtual machine, share the Windows folder that holds them instead (*VM >
     Settings > Options > Shared Folders*, set to *Always enabled*). It appears under
     `/mnt/hgfs/`, where the launchers look. If `/mnt/hgfs` is empty, mount it:

     ```bash
     sudo mkdir -p /mnt/hgfs && sudo vmhgfs-fuse .host:/ /mnt/hgfs -o allow_other
     ```

   The launchers find the files by their name and size (as they were on Windows when this
   folder was made) on their first run. They search this folder, `game/`, `/mnt/hgfs`,
   `/media`, `/mnt` and your home folder, then note where the files are in
   `dump/modules/romfs.cfg`. If a file moves, they look for it again. If one can't be found,
   they say its name and where it was on Windows.

   To point at the files yourself, which also skips searching a large shared folder, set
   `SSBU_NCA=/path/to/<the game's file>` and, for a version folder,
   `SSBU_ROMFS_PATCH=/path/to/romfs_patch.bin`. The launchers remember them after that:

   ```bash
   SSBU_ROMFS_PATCH=~/romfs_patch.bin bash run.sh
   ```

4. **Play:**

   ```bash
   bash run.sh
   ```

   The log goes to `build/play.log` and to the terminal.

`run.sh` plays online, as `Play SSBU.bat` does on Windows: the game joins the online lobby named
in `online_server.txt`, and Local Wireless lists every room that players of the same game version
create, on Windows or Linux ([NETPLAY.md](NETPLAY.md)). The first time, it asks for the name other
players see and keeps it in `online_name.txt`.

- To play offline, use `bash run-offline.sh`, or write `off` in `online_server.txt`. If the lobby
  doesn't answer, the game plays offline by itself after a few seconds.
- The word `off` in `online_direct.txt` keeps all of a room's traffic going through the lobby,
  as on Windows: no direct connections, so the other players don't learn your internet address.

## As an AppImage

`python3 tools/linux/build_appimage.py` makes `dist-linux/ssbu-linux/WindowSmash-x86_64.AppImage` (about 0.5 GB):
the program, its libraries, the module images, fonts, the shader index and the shaders played so far,
clean - no save, no mods, no settings. Running it again replaces it (`--install` also installs it on
this PC). The game's data (the NCA and `romfs_patch.bin`) stays out: each PC needs its own.
It also gives the launchers and `scripts/` of the `dist-linux/ssbu-linux` folder beside it (the one
`run.sh` plays from) this AppImage's, keeping that folder's own lines naming the game data: the two never
start with different launchers.

On another PC:

    chmod +x WindowSmash-x86_64.AppImage
    ./WindowSmash-x86_64.AppImage --install     # to ~/Applications/WindowSmash.AppImage and the applications menu
    ~/Applications/WindowSmash.AppImage         # online; --offline, --lan, --host, --join, --unlock, --deps
    ~/Applications/WindowSmash.AppImage --update /path/to/the/new/WindowSmash-x86_64.AppImage
    ~/Applications/WindowSmash.AppImage --import /path/to/the/old/ssbu-linux   # its settings, mods and the shaders it compiled

A clean start from the AppImage uses the port's own Vulkan renderer (`renderer = vulkan` in its `display.ini`),
the one the visual fixes are in. The AppImage is read-only; everything the game writes goes to its data folder,
`~/.local/share/WindowSmash/` (`WINDOWSMASH_HOME` another; `--data` says where): put your mods in its
`mods/`, your save in its `save/`, and the game data in its `game/` (or anywhere in your home folder).
The settings (`netplay.ini`, `display.ini`, `controllers.ini`) and `build/play.log` are there too. The
first time a new AppImage starts it lays that folder out - its files linked or copied, what an older
AppImage left and this one no longer has removed, shaders of an older translator deleted - and never
touches `save/`, `mods/`, the settings or the shaders you compiled. Its links go through one,
`.appimage`, to the AppImage's mount, so the next starts with the same AppImage only make that link
again (`.appimage-stamp` says which AppImage the folder was laid out for). A new AppImage needs FUSE (`fusermount`,
there on most desktops).

**Two folders of the game on one PC.** The AppImage's data folder and an `ssbu-linux` folder (`run.sh`)
each have their own mods, `mods/windowsmash.toml` (colors moved, left out, named) and
`cache/mods/verdicts.txt` (what was chosen when a mod was checked): a room hosted from one is not the one
hosted from the other. Every launcher compares them and, where a mod both have is set otherwise, says so
before the game starts and at the top of `build/play.log` (nothing is changed):

    Mods set otherwise in /home/me/.local/share/WindowSmash (this start uses this folder's; nothing was changed):
      Midna: lucas.c00 c04 here, c05 in /home/me/.local/share/WindowSmash

`--import <ssbu-linux>` brings that folder's mods (the ones the data folder lacks; one it has is left
as it is) with its `windowsmash.toml` and `verdicts.txt` (the data folder's kept as `*.before-import`).

Before the game starts, the AppImage checks its data folder (`scripts/preflight.sh`). From the
applications menu, where there is no terminal, it says so in a dialog (zenity, kdialog or a
notification); everything is also written down in `build/preflight.log`:

- **No game data:** the game doesn't start. The dialog names the file that is missing and offers to
  open the folder it goes in (and the save's and the caches').
- **No save:** a new one is made at the first start. *Open the save and cache folders* doesn't start
  the game, so you can copy yours in first. A save copied a folder too deep (`save/save_data/`) is
  moved into place if you say so (`save/` is copied to `save_backups/` first).
- **No DLC** (`dump/modules/aoc.cfg` missing or empty): a warning; *Don't warn about DLC again*
  turns it off.

`WindowSmash.AppImage --check` runs the same checks, and the libraries', without starting the game:

    WindowSmash check - data folder: /home/you/.local/share/WindowSmash
      [ OK ] Game data: base-01006a800016e000.nca (14.5 GB), romfs_patch.bin (3.8 GB)
      [ OK ] DLC: 99
      [INFO] No save found: the game makes a new one at its first start. ...
      [ OK ] Libraries and Vulkan driver
      [INFO] Netplay id: none yet (...)

It exits with 0 (all well), 2 (warnings) or 1 (the game cannot start).

## Moving to another PC

The AppImage is the program; your game, save, mods and caches are in the data folder,
`~/.local/share/WindowSmash/` (`--data` says where). Copy what you need from one PC to the other
with a USB drive or disk formatted **exFAT, NTFS or ext4**, not FAT32: FAT32 can't hold a file over
4 GB, and the game's NCA is 14.5 GB.

| | What | Size | Without it |
|---|---|---|---|
| **Needed** | `WindowSmash-x86_64.AppImage` | 0.5 GB | - |
| **Needed** | `game/base-01006a800016e000.nca` and `game/romfs_patch.bin` - both, unchanged | 18 GB | The game doesn't start |
| Recommended | `save/0123456789abcdeffedcba9876543210/` - the whole folder | ~20 MB | A new save, nothing unlocked |
| Optional | `mods/` | varies | No mods |
| Optional, with `mods/` | `cache/mods/` | ~70 MB | The mods' table and hashes made again at the first start: a while with many mods. It is kept by each mod file's size and time, so copy `mods/` and `cache/mods/` with `cp -a`, which keeps the times |
| Optional | `dump/spirvcache/` | ~1 GB | Shaders translated again (the *Preparing shaders* screen, stutter in the first battles). The AppImage doesn't bring it; any GPU can use it |
| Optional | `dump/shadercache/` | ~1.3 GB | The shaders compiled after the AppImage was made: compiled again |
| Optional | `controllers.ini`, `netplay.ini`, `online_server.txt`, `online_name.txt` | KB | The defaults |
| With care | `display.ini` | KB | The other PC's resolution and monitor: may not suit this one |
| **Never** | `netplay_id.txt` | - | Each PC has its own: two PCs with the same id clash in LAN and online rooms |
| Never | `build/`, `*.log`, `mods_join/`, `.appimage`, `.appimage-files`, `.appimage-stamp` and the links | - | Made again, or the other PC's |

Don't copy the whole data folder: many of its files are links into the AppImage's mount, which the
copy would break. Copy the folders above, with `cp -a`: it keeps the files' times, by which the
caches tell a file they know from a changed one.

On the PC you are leaving (`U` the drive's folder):

    D=~/.local/share/WindowSmash
    U=/media/$USER/USB/WindowSmash
    mkdir -p "$U/dump"
    mkdir -p "$U/cache"
    cp WindowSmash-x86_64.AppImage "$U/"
    cp -a "$D/game" "$D/save" "$U/"                                    # needed, recommended
    cp -a "$D/mods" "$U/" && cp -a "$D/cache/mods" "$U/cache/"         # optional (together)
    cp -a "$D/dump/shadercache" "$D/dump/spirvcache" "$U/dump/"        # optional
    cp -a "$D"/{controllers.ini,netplay.ini,online_server.txt,online_name.txt} "$U/" 2>/dev/null

On the new PC:

    U=/media/$USER/USB/WindowSmash
    chmod +x "$U/WindowSmash-x86_64.AppImage"
    "$U/WindowSmash-x86_64.AppImage" --install         # ~/Applications and the applications menu; makes the data folder
    D=~/.local/share/WindowSmash
    cp -a "$U/game/." "$D/game/"
    cp -a "$U/save/." "$D/save/"                       # -> save/0123456789abcdeffedcba9876543210/
    cp -a "$U/mods/." "$D/mods/"                       # optional, and with it:
    mkdir -p "$D/cache" && cp -a "$U/cache/mods" "$D/cache/"
    ~/Applications/WindowSmash.AppImage --import "$U"  # the settings and the shaders (yours kept as *.before-import)
    ~/Applications/WindowSmash.AppImage --check        # all [ OK ]? then play
    ~/Applications/WindowSmash.AppImage --deps         # only if --check says libraries or Vulkan are missing

Copy the game into `game/` before the first start, and take the drive out: the first start looks for
the game data (in `game/` first, then your home folder, removable drives last) and keeps reading it
from where it found it. If it found it on the drive, `--check` says so: copy the files into `game/`
and delete `dump/modules/romfs.cfg`.

The first start on a PC takes longer than the next ones: the data folder is laid out for the
AppImage (once for each AppImage: the next starts only link it again), the game data is looked
for, and without the copied `dump/spirvcache` the shaders are translated again (the *Preparing
shaders* screen). Started from the applications menu, a notification says it is starting.

## In a VMware virtual machine

- Turn on **Accelerate 3D graphics** (*VM > Settings > Display*).
- VMware gives Linux guests OpenGL but, as far as Mesa's drivers go, **no Vulkan GPU driver**. So
  DXVK runs on **lavapipe**, Mesa's software Vulkan renderer, which draws on the CPU, and the log
  says `[gfx] note: this is a software renderer`. Everything works, but the frame rate is low,
  especially in matches. A real GPU with a Vulkan driver should run at full speed, as the same
  renderer does on Windows, but that hasn't been measured on Linux yet.
- **More virtual CPU cores** help the software renderer most (*VM > Settings > Processors*). With
  4, menus run at only a few frames per second. Give the VM as many as the host can spare.
- **Enough memory:** 8 GB is tight with a desktop; 12 to 16 GB is better.
- To see what holds the frame rate back, press **F2**. *Present blocked … ms/frame* is the time
  the game waits each frame for the renderer to finish drawing, and *renderer … ms/frame*
  includes that wait. When nearly all of the renderer's time is the wait, it's the software
  renderer. In `top -H`, its threads are `llvmpipe-0`, `llvmpipe-1` and so on.
- `vulkaninfo --summary` shows which Vulkan device you have.
- Saving the VM's settings while *Shared Folders* is set to *Disabled* turns sharing off. Set it
  to *Always enabled*.
- **Multiplayer from the VM:** playing online (`run.sh`) and joining someone else's private room
  work with VMware's default NAT networking, because the game only sends to the server. Hosting a
  private room (`host-netplay.sh`) is different: other PCs can't reach a relay inside the VM.
  Either switch the VM's network adapter to *Bridged*, or forward UDP port 39420 in *Edit >
  Virtual Network Editor > VMnet8 > NAT Settings*.

## Controls

The same as on Windows.

**Gamepads:** up to 8 players on any pad SDL2 knows (Xbox, PlayStation, Switch Pro and most
others). Each pad that connects becomes the next free player, and a pad unplugged and plugged
back in gets its player back. Buttons go by position, as on a Switch pad: the bottom face button
is the console's B, and so on. **F2** lists the pads. A `gamecontrollerdb.txt` in this folder adds
SDL mappings for pads SDL doesn't know.

**Keyboard** (while the window has focus), on player 1 unless `controllers.ini` says otherwise:

| Switch button | Keyboard |
| :--- | :--- |
| Left stick | Arrow keys |
| A / B / X / Y | Z / X / C / V |
| L / R | A / S |
| ZL / ZR | Q / W |
| + / − | Enter (not with Alt) / Backspace |
| Right stick | I / J / K / L |

| Key | What it does |
| :--- | :--- |
| F1 (or L3 + R3 on a controller: both sticks pressed in) | Overlay, hidden at start (`SSBU_OVERLAY=1` shows it from the start) |
| F2 | Details |
| F3 | Screenshot (into `screenshots/`) |
| F4 | Log one frame's drawing |
| F5 | Depth sampling on or off |
| F6 | 10-second profile (`build/profile_*.txt`) |
| F7 | Switch between docked (1080p) and handheld (720p) while playing; the new mode shows on screen for 2 seconds |
| F8, twice within 3 seconds | Start the game again on the settings menu's **Network** page, to host, join or go back to what the launcher chose (the match in progress ends) |
| L + R + Select + Start on a controller, held a second | Back to the settings menu: the game ends (a room you are in is told you left) and the program starts again on the menu, without its countdown |
| F9 (or Select + Start on a controller, when let go) | The **Network** window over the game: join a room from the list, host one or go offline without leaving the game (Enter / the south button applies, Esc / F9 / the east button closes; the pads and keyboard are the window's while it is open). The game starts again only for a change to or from LAN mode. Not while the game is in a Local Wireless room: leave it first |
| F10 | The **input display** on or off: a small panel over the game with player 1's sticks (each stick's dead zone as a ring, where the pad puts it in white and what the game gets in green), their percentages, a trail of the last quarter second, and the console's buttons and triggers as the game gets them. It never takes the input. Saved in `display.ini` (`input_display`) |
| F11 or Alt+Enter | Switch between a window and full screen |

The settings menu's **Controls** page (Q / E, Tab / Shift+Tab or the shoulder buttons go through Display, Network, Controls and Mods) sets up the controllers, in `controllers.ini`'s `[device default]` (comments and other sections kept): the face buttons' layout (by position, as on a Switch, or by the printed letters), each stick's dead zone (**Stick dead zones** opens a page of its own, `deadzone_left` / `deadzone_right` in the file, with each stick's **snapback** fix - off by default: on, a stick let go fast from far out doesn't register its bounce past the centre (`snapback_left` / `snapback_right`) - and **Test the sticks**: each stick's travel, its dead zone, and what the game gets of it, live, a bounce ignored said so), rumble, and which control presses each of the console's buttons - pick it with the arrows, or press Enter / the south button and then the control on the pad. A picture of the pad in use (Xbox, PlayStation or Nintendo) shows which console button each control presses, the selected one lit, and the sticks live inside their dead zone. It applies to the game that starts. Its **Input display** row opens the input display's page (F10's panel in the game): on or off, its corner, size and opacity, and each of its parts on or off (the dead zone's ring, the pad's stick, the game's stick, the percentages, the trail, the buttons and triggers), with a live preview of it beside them; saved in `display.ini` at Play.

The settings menu's hints name the keys, or the buttons of the controller used last (Xbox, PlayStation or Nintendo names).

In a window, a bar above the picture shows the mode: click it to switch, as F7 does. It isn't
there in full screen.

When the game asks for text (a name, a Smash Tag), a `zenity` text box opens.

## Settings

**At every start**, before the game, a **Settings** menu shows the main display settings:

| Setting | Values |
| :--- | :--- |
| Mode | **Docked (1080p)**, as the game ships, or **Handheld (720p)**: the game believes it is in the hands and draws under half the pixels. For a slower graphics card (an integrated one); the game may also simplify some effects, as on the console. |
| Resolution scale | **50%**, **75%**, **100%**, **150%** or **200%** of the mode's resolution in each direction, shown with what it draws (`75% (960 x 540)` in handheld). The game's picture and menus stay as they are; only the number of pixels changes. Below 100% is lighter on the graphics card (the menu then recommends FSR); above it is sharper on a fast one. |
| Upscaling | **Linear** or **FSR** (AMD FidelityFX Super Resolution 1): how the picture is enlarged to a larger window. FSR keeps edges sharp; it is meant for Handheld in a 1080p (or larger) full screen. |
| Sharpness | FSR's sharpening, 0.0 (the most) to 2.0. Only with FSR. |
| VSync | **On**: every frame at the monitor's next refresh, no tearing. **Off**: shown the moment it's ready (less latency; may tear in full screen). **VRR**: for FreeSync / G-Sync monitors. |
| Window | **Windowed**, **Windowed (Maximized)** (a window filling the screen but the desktop's panels) or **Fullscreen**. |
| Renderer | **DXVK** (Direct3D 11 through DXVK, as the game has always run) or **Vulkan (experimental)**: the port's own Vulkan renderer, with fewer steps from the game's shaders to the graphics card. Experimental: DXVK stays the default. Choosing the other one restarts the game on it, straight past this menu. |

Arrows or a pad's D-pad / left stick move and change; **Enter** or the pad's bottom button
selects; only the pad's **Start** (Menu on Xbox, OPTIONS on PlayStation, + on Nintendo) or **F5**
plays - the Play button shows which, and says **Apply and Play** when a page's settings changed.
**Esc** or the pad's right button goes back (out of a question, a move, a sub-page) and never
plays; the mouse works too (a value's left or right half steps it, a click on Play plays).
Untouched for 10 seconds, the game starts with what was saved. After Play and before the game
starts (the shaders' screen), holding **Select + Start** or **Esc** for a second comes back to the
menu. Play writes
what changed into `display.ini`, keeping your own comments and other settings (the first time,
the file as it was is kept as `display.ini.bak`). `menu = 0` in `display.ini`, or
`SSBU_MENU=0 ./run.sh`, starts straight away. A setting an environment variable fixes
(`SSBU_MODE`, `SSBU_UPSCALE`, `SSBU_PACING`, `SSBU_WINDOW`, `SSBU_RENDERER`) is shown but can't be changed.

### Network page

**Tab** (a pad's L or R, or a click on the menu's title) switches to the **Network** page: how this
start goes online, without picking another launcher. It is saved in `netplay.ini` and used at
every start with `run.sh`, until you set **Connection** back to **As launched**. `host-netplay.sh`,
`join-netplay.sh`, `run-lan.sh` and `run-offline.sh` are a choice of their own: with them the page starts
on **As launched**, and what `netplay.ini` saved stays for the next `run.sh`.

| Setting | Values |
| :--- | :--- |
| Connection | **As launched**: what the script you started chose (`run.sh` the online lobby, `run-offline.sh` offline, `run-lan.sh` LAN mode...). **Create a room (host)**: host a private room here. **Join a room**: join the private room at an address. |
| Your name | The name other players see. Type it. |
| Room name | The private room's name: the same for everyone in it. Type it. |
| UDP port | Hosting: the port the room listens on (39420). Type it or step it with < >. |
| Host address | Joining: the host's `address:port`. Until you type or pick one, Join chooses it: the **last room joined** if it answers (asked directly, so a VPN or internet address works too), else - saying *No room exists at ...* - the **first room found on your network** that is not full. Type it, or pick with < > among the rooms found and the last 5 joined; this PC's own addresses are never offered. Picking one fills the room name too. |

Hosting, the page shows this PC's addresses to give the others (the home network's, and a VPN's
such as Tailscale or ZeroTier when there is one), checks whether the router opens the port by
itself (UPnP) or sits behind your provider's NAT (CGNAT), and suggests which address to share.
Joining, it looks for rooms hosted on the same network: it asks on the room port (39420), which
the host already lets through, so nothing else needs opening. `SSBU_NET_ANNOUNCE=0` on the host
keeps its room from answering.

Joining a room, the game compares its WindowSmash with the host's (the build's date and a hash of its
code: the same code built again counts as the same). When one is older, whoever joins is told -
*Your WindowSmash is older than the host's* or *The host's WindowSmash is older than yours* - over
the game for a few seconds and in the room's mods window; the host is not told. A host from before
this check counts as older. With Room mods set to Never the host isn't asked, so nothing is said.

On a text row, typing edits it, Backspace erases, and Space types a space. Play with Join and no
address goes to Host address first. In the game, F8
twice starts the program again on this page (the game in progress ends; the room you left is told).

Two files in this folder, each written with its defaults and explanations the first time the game
starts (delete one to get the defaults back). They mean the same as on Windows
([docs/PLAYING.md](docs/PLAYING.md) in the source):

**`controllers.ini`:** the keyboard's player, whether pads work while the window isn't focused,
players kept for one pad, `layout = positional` or `labels`, dead zone, rumble strength, trigger
threshold and button remaps, for every pad or for one type (`[device ps5]`), name or GUID. The
log names each pad as it connects, with its type and GUID.

**`display.ini`:**

| Setting | On Linux |
| :--- | :--- |
| `window`, `width`, `height` | `maximized` is a window, maximized (F11 goes to full screen and back to it). `borderless` and `fullscreen` are both the desktop's full screen on the window's monitor, which keeps its resolution. The picture stays 16:9, with black bars when the window has another shape. Unlike on Windows, the window isn't held to 16:9 while you resize it. |
| `mode = docked` (default) or `handheld` | What the menu's Mode sets; F7 switches while playing (not saved). `SSBU_MODE` overrides it. |
| `upscale = linear` (default) or `fsr`, `sharpness = 0.2` | What the menu's Upscaling and Sharpness set. FSR is used only when the window is larger than the game's picture; `SSBU_UPSCALE` overrides it. |
| `menu = 1` (default) | The start-up menu; `0` starts straight away. |
| `renderer = dxvk` (default) or `vulkan` | What the menu's Renderer sets. `SSBU_RENDERER=dxvk` or `vulkan` overrides it. If the machine cannot run Vulkan, the game uses DXVK and says why in the log. |
| `scale = 100` (default) | What the menu's Resolution scale sets: `50`, `75`, `100`, `150` or `200`. It holds for both modes, F7 included. `SSBU_SCALE` overrides it. |
| `pacing = vsync` | The menu's VSync On: the 60-a-second clock, each frame presented at the monitor's next refresh. |
| `pacing = clock` (default) | A steady 60 frames a second. DXVK presents each frame the moment it's ready; a compositing desktop shows it at its next refresh, and full screen without one may tear. To prevent that, start the game with `DXVK_CONFIG="dxgi.tearFree = True" ./run.sh`. |
| `pacing = vrr` | The same clock, for FreeSync / G-Sync monitors with VRR turned on in the desktop or the driver. Best with `window = fullscreen`. |
| `pacing = display` | Follows the monitor's refreshes on Windows; on Linux, it's the clock. |
| `latency`, `hide_cursor` | As on Windows: 1–3 frames the GPU may work ahead, and hiding the idle mouse pointer. |
| `input_display = off` (default) or `on` | F10's input display. `input_display_corner` (`bottom-left`, the default, `bottom-right`, `top-left`, `top-right`), `input_display_size` (`small`, `medium`, `large`), `input_display_opacity` (25–100, default 80), and what it shows, each `on` or `off`: `input_display_deadzone`, `input_display_raw`, `input_display_game`, `input_display_percent`, `input_display_trail` (default `off`), `input_display_buttons`. Windows has no input display. |

**Shaders:** after the menu, before the game. This folder carries the Windows build's compiled shaders that the game has used, and
an index of every shader in the game (`dump/aot`, with its compiler `shaderaot`). At start, the
game compares the two: if shaders are missing from the cache, a **Preparing shaders** screen
compiles them before the game starts, with a bar and the time left. The first time that is the
whole game: about 40,000 shaders, half an hour on a 14-core desktop processor (longer with fewer cores); after that only what is new (a game update, or a new
translator: the screen then shows again). **Esc** starts the game at once: what is compiled is
kept, and the next start carries on with the rest (Esc or Select + Start held for a second goes
back to the settings menu instead). The full cache takes about 2 GB of disk.
`SSBU_PRECOMPILE=0 ./run.sh` starts without the screen. Shaders it can't compile ahead (those
with jump tables, and compute ones) are still compiled the first time they're needed, as is
any shader without the index; DXVK also makes each shader's Vulkan pipeline the first time it
draws, so a new effect can still show a moment late once, if less often.
The Windows build's start-up shader prewarm is off here: under DXVK it made a Vulkan pipeline for
every cached shader at once and held up the first frame (`SSBU_SHADER_PREWARM=1` turns it on).

## Mods

The game loads **skins and other visual mods** made for ARCropolis, the mod loader of the Switch, from
the `mods/` folder (next to `save/`; it is made at the first start). Only files that replace the
game's own files are used: no plugins (`.nro`), no scripts. A mod changes nothing on disk; take it out
of the folder and the game is as before.

### Adding a mod

Unpack each mod into a folder of its own inside `mods/`, so that its files sit at the game's paths:

```
mods/
  Frieren over Palutena/
    info.toml                (optional: display_name, authors, version, description)
    preview.png              (optional: shown when the mod has no portrait of its own)
    fighter/palutena/model/body/c03/...
    ui/replace/chara/chara_3/chara_3_palutena_03.bntx
```

If the mod's archive has one more folder level around `fighter/` and `ui/`, move that inner folder
up. The Mods page notices a mod added, renamed or removed while it is open.

### The Mods page

The start-up menu's **Mods** page shows every fighter as on the game's character select, each with
its own portrait: in colour with a green frame and a count when it has enabled mods, dimmed when
its mods are all disabled, grey without mods. A violet sign of two squares marks two enabled skins in
the same color; a red one, a mod with colors 9 and up; a yellow one, a warning (it changes more than
looks, music, a `config.json`, files another mod replaces too). The label above the grid says which.

Move with the left stick (a cursor, as in the game), the D-pad, the arrow keys or the mouse; **A**
(**Enter**, a click) opens a fighter. Mods that touch several fighters, or none (menus, stages),
are under **Other** at the end, with the mods kept from rooms you joined.

A fighter's page shows its eight colors with their icons, its mods, and the selected one's detail:
a preview split corner to corner (the game's portrait and the mod's), what it changes and its notes.

| Key | Pad | What it does |
| :--- | :--- | :--- |
| Enter | A | Enable or disable the mod (its folder gets or loses a `.` in front); on one of its colors' rows, turn that color on or off |
| Del | X | Delete the mod's folder, after asking (Cancel is chosen first) |
| M | RT / R2 / ZR | Move it to another of the fighter's colors: left/right, then A to place it; on one of its colors' rows, that color alone ([Colors](#colors)) |
| S | LT / L2 / ZL | Share it, or not, in the rooms you host ([Mods in a room](NETPLAY.md#mods-in-a-room)) |
| F | Y | Open the `mods/` folder |
| N | View / Create / − | Its check again: fix it or leave it as it is ([Checking a mod](#checking-a-mod)) |
| Right / Left | D-pad | Show or hide the colors of a mod of several colors, one row each |
| Esc, right click | B | Back to the grid |

Everything applies at the next **Play**.

### Colors

A skin goes in the color its files name (`c00` is color 1 ... `c07` color 8). Moving it (**M** on the
page) moves its model, portraits, voice, effects and victory camera together, and saves where it goes
in `mods/windowsmash.toml`; a folder name ending in `-c05` does the same. Some fighters' colors are
different characters (Steve and Alex, the Koopalings, Hero...): a skin moved between them may keep the
other one's voice.

Placing a skin in a color another enabled skin of the fighter already uses asks what to do with that
one: **Leave out its color** (chosen first; **Disable** it instead when that is its only color),
**Swap** (it goes to the color yours leaves, when that color is free), **Place anyway**, or **Cancel**.
A color moved onto several skins asks about each in turn. Two enabled skins in the same color: the
first in alphabetical order is the one the game shows, and the page marks both with the violet sign
(on their cards, on the fighter's tile, on the color) and says in the detail which one shows.

A mod of several colors (a pack) shows how many on its card, with an arrow: **Right** opens it, one row
per color under the card, in the order they load ("Color 6"; "Color 3 - in slot 8" when its color 3 was moved to the eighth), **Left**
closes it. A click on the selected card does the same. Only one pack is open at a time. On a color's
row the preview shows that color, and:

- **A** (**Enter**, a click on its tag) turns that color off or on. A color off loads nothing: no
  model, portraits, voice or effects. While any color is off, the mod's files for all of the fighter's
  colors (its parameters, say) don't load either, since they would change the colors you turned off;
  the first time, the note says so. The last color on can't be turned off: disable the mod instead.
  This is saved in `mods/windowsmash.toml` as `<fighter>.c0X = "off"`; the mod's folder isn't touched.
- **M** moves that color alone: **Left**/**Right** and **A** to place it, **B** to cancel; either way you
  are back on its row. The other colors stay where they are; onto another color of the same mod, the
  two swap. A color off has to be turned on first. A click on one of the page's colors moves the
  selected row's color there.

**M** on the pack's card moves all its colors together, as with any mod.

Only the colors a mod brings a skin for count as its colors: a body (`model/body/c0X`) or portraits the
game has per color. What else it keeps in another color - Incineroar's belt and ropes in `c00`, Ganondorf's
beast (`boss/ganonboss`), effects - goes with its skins: each of them loads it at its own color, moved and
turned off with it, and the color it came from keeps the game's. A portrait the game only has in `_00`
(`chara_7`) loads there as before. And each skin loads whole: many packs bring the full model and voice in
`c00` and only what changes in the other colors, counting on the game sharing the rest; each of those
colors gets those `c00` files as its own (only those the game really has the same in both), so turning
`c00` off or moving it leaves the others as they were. What each color gets is worked out once per mod
and kept in `cache/mods/colors/<hash>/plan.txt`, one line per file; the mod's folder isn't written.

A skin's name shows only in its color, and moves with it. Mods name their skins in
`ui/message/msg_name.msbt` (a whole copy of the game's names: on its own it would rename every color of
the fighter) or in `msg_name.xmsbt` with `ui/param/database/ui_chara_db.prcxml` or `.prcx` (ARCropolis'
way: an index of their own for their colors). Neither file is loaded as it is: each color a mod has a
skin in gets its name under an index of its own, and every mod's names go into one copy of the game's
`msg_name` and `ui_chara_db`, made in `cache/mods/names/`. So two mods with names no longer undo each
other, and a skin turned off takes its name with it. Names that don't depend on the color (the one in
some menus, the specials, the Final Smash) change only with a mod that has all 8 colors. Names of other
fighters in a mod's `msg_name.msbt` are left out (the log says how many). The detail says the name each
color gets. `SSBU_MODS_NAMES=0 ./run.sh` loads those files as they are, as before.

You can give a color a name of your own, whether the mod names it or not: **R** (a pad's right stick
pressed: R3, RS; or a click on *Name this color*) on one of a pack's color rows, or on the card of a
skin of one color. Type it, or use the keyboard on the screen: the D-pad chooses a key, the south
button presses it, the west one erases, the north one types a space, Start saves, the east one cancels
(capitals at the start of each word; the first key, Shift). Empty gives the color its mod's name back,
or the game's. It's saved in
`windowsmash.toml` as `<fighter>.c0X.name = "..."`, by the mod's own color, so it goes where the color
goes. The game shows it as typed in its name and in capitals where it uses them. A `ui_chara_db.prc`
of another game version in a mod (it would not load) no longer takes the names away: they go on the
game's. In a room, the names the host gave its colors go to whoever joins too; in overlay mode your
names and the host's are both shown (yours win on a color both of you named).

On a fighter's page, the row of its eight colors stays at the top while the list of mods scrolls, and
under each color it says which mods are there: the one the game shows, then the selected mod (in
green) if it's there too, the second one, or how many more.

### Checking a mod

When the menu opens, each enabled mod is checked once (again only when its files change). Most
mods are fine. Some, made for ARCropolis, load better with a fix, and the menu asks about each of those
in turn, on the Mods page:

- **A region suffix** (`vc_<fighter>_c04+us_en.nus3audio`): served without it, so the game finds it.
- **A voice of no color** in a mod of one color: served as that color's, so the other colors keep
  theirs.

One fix is always made, without asking: **a sound bank of its own**. Most of a fighter's eight colors
share one sound bank in the game (all of Lucas's are 4040, all of Ganondorf's 4023). A voice mod for one
color with that shared bank takes over the voice of the same fighter's other colors in a match (Big
Smoke's voice on Dr. Eggman), and two of them in one match can leave it on its loading screen (Midna and
Skull Kid on Lucas). So each such color gets a bank with an ID of its own (a copy of the game's bank,
when the mod brings only the sounds), at the color the mod is moved to - whatever was chosen for the
mod, and in a room whatever the host chose. The log says `served as "vc_lucas_c04" with the mod's own ID …`.

It also warns about what it can't fix: fewer sounds than the bank expects, a sound file that can't be
read (it isn't loaded), files that change every color of the fighter.

| Choice | What it does |
| :--- | :--- |
| **Fix** | Loads the mod with the fixes, from now on. |
| **Disable** | Disables the mod. |
| **Leave as is** | Loads it as before, and doesn't ask again. |
| **Fix all** | Fixes the ones left (shown when three or more are left). |
| Esc / B | As it is this time only; asked again next time. |

With more than three mods to ask about, one question comes first for all of them: **Fix all** (the
ones with fixes are fixed, the ones with warnings only are left as they are), **Review one by one**
(then the questions above), or **Leave all as is**.

Fixing never changes the mod's folder: the fixed files go to `cache/mods/normalized/`, the choices to
`cache/mods/verdicts.txt`, and the same folder still works in ARCropolis. The mod's detail says what
was found and what was chosen; **N** (View / Create / − on a pad) asks again. With `menu = 0`, a mod
nobody chose for loads as it is, and the log says so. `SSBU_MODS_NORMALIZE=0 ./run.sh` loads every mod
as it is, whatever was chosen (to rule the fixes out).

A color's sound always comes whole from one mod: when two mods would give one color the samples of
one and the bank of the other, neither loads and the game's sound stays (the log says which).

### What doesn't work yet

- New colors (`c08` and up): those files are left out.
- Music (`stream:` files) and crowd cheers (`vc_<fighter>_cheer`).
- Parameter patches (`.prcx`, `.prcxml`) beyond the name indices of `ui_chara_db` (the announcer's
  call, for one), and a `.prc` made for another game version (it is skipped, with a note in the log).
- Other `.xmsbt` files than `msg_name` (song titles...).
- A `config.json` is read for the new files it adds; anything else in it is not.
- Windows: the Windows build doesn't read `mods/` yet.

### Online

A mod that changes how the game plays (parameters, animations: anything but models, portraits,
voices and effects) can make an online match desync with players who don't have it. The Network
page and the details of <kbd>F2</kbd> say when one is enabled. How rooms share mods:
[Mods in a room](NETPLAY.md#mods-in-a-room).

### When a mod breaks the game

If the game crashes, freezes, stays on its loading screen or doesn't finish starting with mods
enabled, the next start opens the menu on the Mods page (even with `menu = 0`), says what happened and
which mod it was loading at the time, and offers:

| Choice | What it does |
| :--- | :--- |
| **Disable** *the mod* | Disables that mod; the others load. |
| **Back to the mods that last worked** | Disables the mods enabled since the last start that worked. |
| **Start without mods this time** | This start only; nothing is changed. |
| **Ignore** (Esc / B) | Starts as before. |

The game counts as started once its menus have loaded (frames for 20 seconds and its menus' textures
made), not merely when frames come: a loading screen makes frames too. After 90 seconds on the loading
screen the log says so (`[mods] … still loading`) and names the mod it read last; close the game
then, even normally, and the next start offers to disable that mod. A match that stays on its loading
screen once the menus have loaded gets a line too, after 60 seconds: `[mods] the battle has been
loading for 60 s; last mod files asked for: …` - send that `build/play.log` with the report.

Nothing is ever deleted. If it fails twice in a row with the same mods and nobody chose anything,
the game starts without them (they stay enabled) and says so. To start without mods on purpose,
hold **Shift** (or **L + R** on a pad) while the game starts, or run `SSBU_MODS=0 ./run.sh`.

The game keeps what it needs in `cache/mods/`: `table.bin` (the archive's table, rebuilt when a mod
changes), `session.txt` and `last_good.txt` for the above, and `normalized/` and `verdicts.txt` for
the checks ([Checking a mod](#checking-a-mod)). The log's `[mods]` lines say what was
loaded, and which mod file the game was reading last.

## Other launchers

| Launcher | What it does |
| :--- | :--- |
| `run-offline.sh` | The game without going online, as `Play SSBU Offline.bat` on Windows. |
| `host-netplay.sh`, `join-netplay.sh` | A private room, as `Host/Join SSBU Netplay.bat` on Windows ([NETPLAY.md](NETPLAY.md)). Every player needs the same game version: 13.0.5 can't play with 11.0.0. |
| `unlock-all-fighters.sh` | The unlock tool, on this folder's save. Run it with the game closed. Like `Unlock All Fighters.bat`, it knows the save layouts of 11.0.0 and 13.0.5 (it reads which one this folder's game is) and changes nothing for another version. |

## Saves

`save/` is a copy of the Windows save of the same game tree (its `save\` folder), taken when this
folder was made. The two don't sync: copy `save/` back to that folder on Windows to carry progress
back.

> [!WARNING]
> Unpacking a newer `ssbu-linux.tar` over this folder replaces `save/`, so copy it somewhere
> first. It also replaces `online_server.txt`; `online_name.txt` stays.

## If something goes wrong

| What you see | What to do |
| :--- | :--- |
| *Some libraries the game needs are not installed* | Run `bash install-deps.sh`. |
| A black window, or `cannot create the window` / DXVK errors in the log | Run `vulkaninfo --summary`. If it lists no device, install `mesa-vulkan-drivers`. |
| No sound | SDL uses PulseAudio or PipeWire. Check the log for `[audio]` lines. |
| A crash or a freeze with mods enabled | The next start offers to disable the mod it was loading ([When a mod breaks the game](#when-a-mod-breaks-the-game)). |
| A crash | It writes `reports/crash_<date>_<time>.txt`: the guest function and host frames (`*** host exception`), also at the end of the log. Send it with `build/play.log`. When the port stops the game itself (something it can't do yet), it writes `reports/stopped_*.txt`. |
| A freeze (no new picture for 5 seconds) | It writes `reports/freeze_*.txt`, again at 30 and 120 seconds: every thread's stack and who holds the renderer's locks. `SSBU_WATCHDOG=0` turns that off. Windows also writes minidumps; Linux doesn't, so a core dump, if your system keeps them, is the closest thing. |
| A low frame rate on an integrated graphics card (the GPU at 100%: `DXVK_HUD=fps,gpuload ./run.sh` shows it) | In the start-up menu, Mode **Handheld (720p)** and Upscaling **FSR**, and play in full screen (F11): the game draws under half the pixels, and FSR enlarges them to the screen. Still too slow: Resolution scale **75%** (or 50%). |
| Stutter | `SSBU_HITCH=40 ./run.sh` logs every frame over 40 ms with what the game's main, vsync and renderer threads spent it on (`[hitch]` lines in the log). |
| Suspected trouble with write tracking | `SSBU_WRITE_WATCH=protect` makes the renderer track CPU writes with page protection instead of the kernel's write tracking (`userfaultfd` + `PAGEMAP_SCAN`, Linux 6.7 and later). Use it only to rule that out. The log's first lines say which one is in use. |

## Building it

You can build the Linux program on Ubuntu itself, from your own game files, keys and firmware.
No Windows machine is involved. It can also still be cross-compiled on Windows, next to the
Windows build ([below](#cross-compiling-on-windows)). Both ways give the same program: the same
compiler flags, linked against Ubuntu 22.04's glibc, so it runs on Ubuntu 22.04 or newer, on
Debian 12 or newer, and on the distributions based on them.

### On Ubuntu

You need about **40 GB free** and **16 GB of RAM** or more. The first build takes from one to a
few hours (with 4 jobs on less than 16 GB of RAM, the longer end); later ones take minutes. In
the WindowSmash folder:

1. **Install the build tools:**

   ```bash
   sudo apt install clang lld llvm bison flex python3-venv
   ```

2. **Set up Python for WindowSmash.** Ubuntu's own Python doesn't take extra packages, so
   WindowSmash gets an environment of its own, in `.venv`:

   ```bash
   python3 -m venv .venv
   ```

3. **Fetch the third-party parts** into `linux-toolchain/`, next to the WindowSmash folder:
   Ubuntu 22.04's libraries (the sysroot), DXVK, vkd3d, SPIRV-Headers and Vulkan-Headers. Each download is
   checked before it is used. The libraries come from one fixed moment of the Ubuntu archive,
   checked against its signature, so every machine gets the same ones.

   ```bash
   python3 tools/linux/fetch_toolchain.py
   ```

4. **Build:**

   ```bash
   .venv/bin/python tools/build_game.py
   ```

   It asks where your game files, keys and firmware are. When yuzu (or eden, sudachi, citron,
   suyu) or Ryujinx has them, it offers their folders, Flatpak installs included. It then does
   what [docs/BUILDING.md](docs/BUILDING.md) describes for Windows, up to the program, which is
   `build-linux/ssbu`. Stopped or failed, it carries on from where it was when you run it again.
   `--jobs N` sets how many files compile at once; `--check` only checks the tools.

5. **Play on this machine:**

   ```bash
   python3 tools/linux/package_linux.py --link
   ```

   ```bash
   bash dist-linux/ssbu-linux/run.sh
   ```

   `--link` makes `dist-linux/ssbu-linux` from links to the build instead of copies: it takes a
   few megabytes, a new build is played without running it again, and the shaders the game
   compiles are kept in `dump/shadercache`. From there, everything in this guide from
   [Setting up](#setting-up) step 2 on applies.

   To take the game to **another machine of yours**, make a folder to copy instead:
   `python3 tools/linux/package_linux.py --tar` writes `dist-linux/ssbu-linux.tar`.

The build also indexes the game's shaders (`tools/shader_aot.py --index`, about a minute:
`dump/aot/programs.pack` and its keys), so the first start shows the **Preparing shaders** screen
(see [Settings](#settings), **Shaders**) - a build made on Linux has no shader cache from a Windows
build to start from.

| Commands | What they do |
| :--- | :--- |
| `fetch_toolchain.py` | Makes `linux-toolchain/` (or the folder `SSBU_LINUX_TOOLCHAIN` names). Run again, it fetches only what is missing or changed. `--list` shows what it would fetch. |
| `build_game.py` | On Linux, `--target linux` is the default. Steps 1 to 8 are the Windows build's. Step 9 is `recomp.py gen-all` (the game's C, without compiling it for Windows), `tools/linux/build_vkd3d.py` once, and `tools/linux/build_linux.py`. |
| `package_linux.py` | `--link` to play here, `--tar` for a folder to copy: they don't go together. |

The LLVM tools are found on `PATH` (`clang`, `ld.lld`, `llvm-ar`, `llvm-nm`), else as
`/usr/lib/llvm-NN/bin` or with a version suffix (`clang-20`); `SSBU_LLVM_BIN` names their folder
outright. `SSBU_BISON` and `SSBU_FLEX` name bison and flex.

### Cross-compiling on Windows

The Linux program can also be cross-compiled on Windows, next to the Windows build. It compiles the same
generated C again, so build the game tree for Windows first (`tools/recomp.py`; for a version
folder, `--tree`). You also need Visual Studio's Clang (`clang.exe` and `ld.lld.exe`, or name
their folder in `SSBU_LLVM_BIN`) and Python 3.

The third-party parts go in `linux-toolchain/`, next to the checkout (or in the folder named by
`SSBU_LINUX_TOOLCHAIN`):

| Folder | What goes there |
| :--- | :--- |
| `sysroot/` | These Ubuntu 22.04 (jammy) amd64 packages, each `.deb`'s data archive extracted into it: `libc6`, `libc6-dev`, `linux-libc-dev`, `libgcc-s1`, `libgcc-11-dev`, `libstdc++6`, `libstdc++-11-dev`, `libsdl2-2.0-0`, `libsdl2-dev`, `libopus-dev`, `libvpx-dev`. Linking against 22.04's glibc keeps the program runnable on 22.04 and anything newer. |
| `dxvk-native/` | DXVK's native Linux build, version 3.1.1 (`dxvk-native-3.1.1-steamrt-sniper.tar.gz` from DXVK's releases), so that `dxvk-native/usr/lib` holds `libdxvk_d3d11.so.0` and `libdxvk_dxgi.so.0`. |
| `dxvk-headers/include/native/` | `include/native` from the DXVK 3.1.1 source, with mingw-directx-headers in its `directx/` folder (the commit DXVK 3.1.1 uses, `9df86f2`). |
| `src/vkd3d-2.1/` | The vkd3d 2.1 source. |
| `src/SPIRV-Headers-<version>/` | SPIRV-Headers, for example `vulkan-sdk-1.4.363.0`. |
| `src/Vulkan-Headers-<version>/` | Vulkan-Headers of the same Vulkan SDK, for example `vulkan-sdk-1.4.363.0` (the Vulkan renderer's headers). |
| `winflexbison/` | win_flex_bison 2.5.25 (`win_bison.exe`, `win_flex.exe` and `data/`), for vkd3d's parsers. |
| `dxvk-win/dxvk-3.1.1/` | Optional: DXVK 3.1.1 for Windows, for `tools/linux/wintest.py`. |

Then, from the checkout, run these three in order:

```bash
python tools/linux/build_vkd3d.py linux
```

```bash
python tools/linux/build_linux.py --jobs 16
```

```bash
python tools/linux/package_linux.py --tar
```

| Command | What it does |
| :--- | :--- |
| `build_vkd3d.py` | Builds vkd3d-shader, once. |
| `build_linux.py` | Builds the game tree it finds (a built `v13.0.5` folder first, else the main one) into `build-linux/ssbu`, about 1.2 GB, with `ssbu.syms` for the profiler. `--port <tree>` names another tree. Each output folder holds one tree's game, so build another tree's into its own `--out` (for example `build-linux-11.0.0`). The first build compiles every game file again, about 25 minutes with 20 jobs; later builds only redo what changed. |
| `package_linux.py` | Makes `dist-linux/ssbu-linux` from it, and `ssbu-linux.tar` with `--tar`. `--build` and `--out` package another tree's build. |

To check the Linux renderer path without a Linux machine, `python tools/linux/wintest.py --vkd3d`
builds the Windows program with this runtime drawing through DXVK and compiling its shaders with
vkd3d-shader. `tools/linux/wintest_run.sh <program> <name>` runs it through the menus (no match)
with copies of the save and shader cache, and `tools/linux/compare_shots.py` compares two such
runs' captures.
