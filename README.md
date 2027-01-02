<div align="center">

<a href="https://recomplauncher.com/game/grrport"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

<a href="https://github.com/junminlee2004/GRRport/releases/latest"><img src="https://img.shields.io/github/v/release/junminlee2004/GRRport?style=for-the-badge&label=Download&color=2b2b2b" alt="Download the latest release"></a>
<a href="https://github.com/junminlee2004/GRRport/releases"><img src="https://img.shields.io/github/downloads/junminlee2004/GRRport/total?style=for-the-badge&color=2b2b2b" alt="Downloads"></a>
<a href="https://discord.gg/hnHRpzxGzG"><img src="https://img.shields.io/badge/Discord-Join-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Discord"></a>
<a href="https://ko-fi.com/junminlee2004"><img src="https://img.shields.io/badge/Ko--fi-Support-29ABE0?style=for-the-badge&logo=kofi&logoColor=white" alt="Ko-fi"></a>

</div>

<!--
SPDX-FileCopyrightText: 2026 GRRport
SPDX-License-Identifier: GPL-2.0-or-later
-->
<h2 align="center">
  <b>GRRport - a genuine native port for Gravity Rush Remastered</b>
</h2>
<img width="2174" height="1204" alt="GRR cover" src="https://github.com/user-attachments/assets/38379603-3520-48c7-8c28-f0b412956c42" /><b>

<b>
  
**No CPU emulation, no GPU emulation, no GPU command translation, no shader recompiler, no reading and/or writing PM4:** 

<b>

GRRport executes the x86-64 instructions in the Gravity Rush Remastered game executable natively on PC (for CPUs that don't support SSE4a, BMI1, LZCNT, F16C, MOVBE, those instructions are patched AOT with equivalent instructions compatible for that CPU by using trampolines - this is NOT CPU emulation since the executable is still x86-64 and is executed natively on your x86-64 CPU on PC.) The exceptions are the ARM64 builds such as macOS, which statically recompile the game's x86-64 executable and modules to ARM64 libraries, which are then natively executed by the GRRport runtime. 

<b>

**The game's graphics were completely rewritten for PC** via a native Vulkan renderer (the game's render passes have been rebuilt as its own Vulkan code: `renderer.cpp, ssao.cpp, dof.cpp, exposure.cpp, particles.cpp, comics.cpp, screen.cpp` etc.) in `src/graphics/grrport/grr` that runs **handwritten (`src/graphics/grrport/grr/shaders`) GLSL shaders** that recreate visuals produced by the original GCN shaders. 

<b>

**As a disclaimer, this port does not rewrite the entire source code of the game (just the graphics source code). Since the game's executable already contains x86-64 code, a developmental shortcut was made to natively execute the code in the game's executable directly. It does, however, port the graphics by reverse engineering each graphical pass and rewriting them natively for Vulkan** (this is not static recompilation). The original game logic is patched via a runtime memory patcher for enhancements, for high frame rates and to prevent the game from wasting resources building PS4 GPU Commands (unused by the native renderer). Your game files are never changed. Thus, this project is a fully native runtime that runs Gravity Rush Remastered by natively executing original code and porting (rewriting not translating, recompiling AOT/JIT, or running via an abstraction layer) the game's graphics renderer.

<b>
  
**All shader pipelines are precompiled** at boot and stored on disk so there is no shader stutter during gameplay. There is no AOT/JIT GCN -> SPV shader translation. This project utilizes its own original, human readable, handwritten GLSL shaders. As such, shader translation is unnecessary and is unused by this project. A runtime translates the firmware libraries the game calls on the PS4's operating system into native PC operating system solutions (little to no performance overhead like WINE).




</b>

<img width="3840" height="2160" alt="rankings" src="https://github.com/user-attachments/assets/ab832f64-62b7-41f4-b03e-ad2c9825529d" /><b>

<b>

Create a shadnet account here to get access to online features: https://shadps4.net/shadnet/register/

**Check out the following playlist if your dump is in .PKG format:**
[https://www.youtube.com/watch?v=O8z6QPOaGDg&list=PLOgHncbXc__M&pp=sAgC](https://www.youtube.com/watch?v=rZ5jZToJVHE&list=PLOgHncbXc__M&index=9)

**Join the GR2fork discord server** (new) here for extended support. Anyone who wants to lurk for general game discussion surrounding gravity rush 1 and 2 are also welcome -> https://discord.gg/hnHRpzxGzG

**Support Me Here** for more features and projects in the Future: https://ko-fi.com/junminlee2004

-------




# **System Requirements**
Generally, a GPU with **Vulkan 1.2** support is required. 
For NVIDIA GPUs, a GPU architecture equivalent to or newer than Kepler is required. For AMD GPUs, a GPU architecture equivalent to or newer than GCN 1.0 is required. For Intel GPUs, a GPU as new as Intel HD Graphics is recommended. 

<b>
  
**For Windows**, Windows 10 version 1809 or newer is required. 

<b>

**For Linux**, an x86-64 system as new as Ubuntu 24.04 is required to run the AppImage. 

<b>

**For macOS**, only Apple silicon devices are supported. macOS 26 or newer is required. The minimum hardware requirements for Apple Silicon Macs are an M1 Air base model or a MacBook Neo.

On a Mac, macOS blocks the app the first time: open System Settings > Privacy & Security and click Open Anyway. On its first start the app recompiles the game from your dump for your Mac, which takes a few minutes and needs Apple's Command Line Tools (the app offers to install them); the result goes in the folder "recompiled" beside the app.

<b>

Android release is planned. Stay tuned!

At least 4 GB of RAM is recommended. At least 1.5 GB of VRAM is required.


| | 720p 60fps LOW PRESET | 800p 144fps PS4 ORIGINAL PRESET | 1080p 700fps PS4 ORIGINAL PRESET | 4K 360fps MAX PRESET |
|---|---|---|---|---|
| CPU | intel i3 8130u | STEAM DECK | Ryzen 5 5600x | Ryzen 5 5600x |
| GPU | intel UHD 620 | STEAM DECK | RTX 2080ti 11 GB | RTX 5070 ti 16 GB |
| RAM | 6 GB (unified) | 16 GB (unified) | 8 GB | 8 GB |

> [!NOTE]
> Upscaling and/or frame generation is NOT considered for these fps numbers but may be used to optionally improve fps further.
> Currently, Windows, Linux and macOS are supported.

# **Included Features**

- A fully native renderer built from the ground up pass by pass
- 30-1000fps supported, with gameplay timing remaining constant at framerates lower and above 60 fps 
- 544p-8k resolution supported
- Ultrawide (21:10, 21:9, 2.39:1, 32:10, 32:9), 4:3, 3:2, and 16:10 supported, without stretched UI, comics or movies
- Texture Streaming controls VRAM budget from 1 GB up to 32 GB
- Support for older/weaker GPUs with fewer features (no geometry shaders, no 64-bit integers in shaders)
- Support for Intel CPUs as old as Sandy Bridge (no AVX2, BMI1, F16C, MOVBE)
- Support for AMD CPUs as old as Bulldozer (no AVX2, BMI1, F16C, MOVBE)
- Gravity Slide Motion Steering: use a controller's motion sensor to steer when gravity sliding (off by default)
- Touch screen gestures: pinch to zoom the map, hold two fingers for a gravity slide, swipe to evade or to turn comic and dialogue pages, tap any button prompt on the screen, tap a boss's marker for the finishing move (see below for details)
- Fully customizable graphics presets
- Menu Style: you can customize the menu UI of the game to either have the default PS4 remastered UI or the Vita UI for the classic look

| | |
|---|---|
| <img width="683" height="384" alt="GRR ps4" src="https://github.com/user-attachments/assets/fd53eb78-d888-4358-a3a6-d6e863318098" /> | PS4 remastered style in game graphics menu (default). |
| <img width="683" height="384" alt="GRR vita settings" src="https://github.com/user-attachments/assets/77c8c04b-d86b-4c50-ade5-0bdddc0194a5" /> | PS VITA style in game graphics menu for those who prefer the classic feel. |
| <img width="3810" height="2141" alt="GRR map" src="https://github.com/user-attachments/assets/18e46c51-ae6b-40ba-93d6-f0e70643354a" /> | PS4 remastered style menu ui (default). |
| <img width="3840" height="2160" alt="GRR vita menu" src="https://github.com/user-attachments/assets/7b4f0524-dbc4-484c-8ee9-06fb7b42fa7a" /> | PS VITA original style menu ui. |

- Trophy list in game (F1, or L3 + R3 on a pad)
- Graphics settings in the pause menu's Settings tab, with changes applied live whenever possible
- Field of view setting: 80% to 150% of the original camera view
- Level of detail settings for the near environment and characters (25% to 250%) and for far districts (100% to 400%)
- Object draw distance setting (25% to 250%) and screen shake setting (0% to 100%)
- Pedestrian density setting: the PS4's crowds, half or a quarter of them
- Outlines, distortion, half resolution particles and half resolution ambient occlusion settings
- High and Max shadows above the PS4 original setting and Medium, Low and Lowest below them
- graphics settings to hide health bar, gravity meter, and crosshair
- Fully game region-agnostic (Asia, China, Europe, USA, Japan regions all supported)
- The game in all 16 of its languages, regardless of the region your copy is from
- Launcher GUI contains all 31 console region languages, fully navigable via controller input.
- Native mouse input (controls camera, menus, the map and comics)
- Fully bindable gamepad and keyboard bindings and button prompts
- launcher sliders for special attack and gravity slide controller sensitivity
- audio volume slider up to 500%
- Exit to Desktop on the title screen and in the pause menu
- Right stick or mouse tilts comics and the map when the pad has no gyro (or there is no pad)
- multiple hotkeys for in game QOL features (see below for details)
- Archives that differ from a good dump are named at start (USA, Asia and mainland China versions). Loose-file dumps (extracted archives) are accepted but not compared
- Verify Game Files under Options > Paths: reads the five archives in full and compares them with a good dump
- Import Save under Options > Paths: takes over your saves from shadPS4 or GR2fork
- Import Trophies under Options > Paths: adds the trophies you earned in shadPS4 or GR2fork
- Steam Deck preset
- HDR support
- Online rankings and trophies through shadNet
- Cheats & Extras: unlock every costume, swap Kat as Queen Alua or Raven, infinite gems, gravity and special attacks, invincibility, no low gravity alert sound, Skip Intro
- SGSR 2 + FSR 1 upscaling
- FSR 3.1 + FSR 4.1 + DLSS support (Windows + Linux) + XeSS support (Windows Only)
- FSR 3.1 Frame Generation
- NVIDIA Reflex Low Latency + AMD Anti-Lag 2 + generic device agnostic low latency mode
- Keyboard, PLAYSTATION, XBOX, NINTENDO and STEAM (Steam Deck, Steam Controller) button prompts for GRR
- Auto update on launcher startup

<b>

<img width="804" height="514" alt="GRR launcher" src="https://github.com/user-attachments/assets/b0fce4c5-a830-48ee-ba6c-54eb9637f2c8" />

  
> [!NOTE]
> You can launch Gravity Rush Remastered without the launcher by using the -nolauncher launch option.



# Keyboard and Mouse + Controller Mappings

| Button | Function |
|-------------|-------------|
F10 | FPS Counter (press repeatedly to cycle through off, small, medium, large font size)
F12 | Screenshot (saved to userdata/screenshots)
F11 | Fullscreen
F1 | Trophy list
F9 | Pause game
Keypad +/- | Volume up/down
F8 | Reload bindings
Ctrl+Shift+End | Quit Game

> [!NOTE]
> Xbox and DualShock controllers work out of the box. The trophy list is L3 + R3 on a pad. Keys and buttons can be changed under Options > Mouse & Keyboard > Key Bindings and Options > Controller > Button Bindings.

## Controls

The mouse turns the camera (native mouse input). Keys can be changed in the launcher under Options > Mouse & Keyboard > Key Bindings, and controller buttons under Options > Controller > Button Bindings.

| Game Function | Controller | Keyboard & Mouse |
|---|---|---|
| Move Forward | Left stick up | W |
| Move Back | Left stick down | S |
| Move Left | Left stick left | A |
| Move Right | Left stick right | D |
| Jump | Cross | Space |
| Normal Attack | Square | Left Mouse Button |
| Special Attack | Triangle | F |
| Stasis Field (Grab) | Circle | R |
| Shift Gravity | R1 | Right Mouse Button |
| Return Gravity | L1 | Q |
| Gravity Slide (Hold) | L2 + R2 | Left Shift |
| Evade | R2 (with a direction held) or swipe the touch pad | E |
| First-person View | D-pad up | 1 |
| Reset Camera | D-pad down | Middle Mouse Button |
| D-pad left | D-pad left | Left Arrow |
| D-pad right | D-pad right | Right Arrow |
| Close-up | Tap the touch pad | C |
| Pause | OPTIONS | Esc |

### Touch screen

| Game Function | Touch Screen |
|---|---|
| Move the camera | Drag one finger slowly |
| Evade | Swipe quickly in the direction to evade |
| Gravity Slide (Hold) | Hold two fingers on the screen |
| Finishing move on a boss | Tap the marker on the boss |
| Next and previous comic panel or line of dialogue | Swipe left and right |
| Zoom in/out on the map | Move two fingers apart or together |
| Press a button in a menu | Tap it |
| Press or hold any button prompt shown in the game | Tap or hold it |

### Pause menu

The pause menu and maps always retain their keybindings regardless of the keybindings bound.

| Menu Function | Controller | Keyboard & Mouse |
|---|---|---|
| Previous and next tab | L1 and R1 | Q and E |
| Move and change settings | Left stick or D-pad | WASD or the arrow keys |
| Confirm | Cross | Space, Enter or Left Mouse Button |
| Close or go back | Circle | Esc or Right Mouse Button |
| View Tutorials | Square | 1 |
| Set to Default (Settings tab) | Cross | 2 |
| Exit to Title | Triangle | Backspace |
| Exit to Desktop | R2 (Settings tab) | Delete |
| Scroll a mission's text | L2 and R2 | Mouse wheel over the text, or drag it |
| Go to Kat (Map) | D-pad left | Left Arrow |
| Go to the nearest manhole (Map) | D-pad down | Down Arrow |

### Pause menu with Menu Style set to Original

The PS Vita version's menus have the same keybindings as the remastered menu, and the mouse can be used to tap and drag on the screen.

| Menu Function | Controller | Keyboard & Mouse |
|---|---|---|
| Open the map from the pause menu | R1 or the touch pad | M |
| Navigate from one button to the next | Left stick or D-pad | WASD or the arrow keys |
| Press the button | Cross | Space, Enter or Left Mouse Button |
| Next button on the left side: map, missions, powers and help | L1 | Q |
| Go to the next button on the right side of the map | R1 | E |
| Hold or let go of a slider in the options, which left and right then move | Cross | Space or Enter |
| Zoom in/out on the map | L2 and R2 | Mouse Wheel |



# Contributing

If you want to contribute, please feel free to do so by reporting issues or submitting pull requests :)

# Special Thanks

- [**ShadPS4**](https://github.com/shadps4-emu/shadps4): An open source PS4 emulator written in C++. ShadPS4 along with my fork, GR2fork, provided the basic structure for this codebase, tooling necessary for research and development, and served as reference for this project's native execution of x64 code of PS4 binaries and graphical output.
- [**bloodborne-recomp**](https://github.com/bloodborne-native/bloodborne-recomp): A static recompiler for Bloodborne. For ARM64 devices, the static recompiler was used to read GRR's x86-64 executable and modules and write its functions out as C, which a compiler turns into native libraries the game loads. 
- [**bbcpu**](https://github.com/bloodborne-native/bbcpu): A custom runtime was developed from bbcpu to run the recompiled libraries natively on ARM64 devices without relying on an interpreter (0 interpreted instructions).
