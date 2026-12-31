# The `main` branch

This branch is the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) at its **nightly of 2026-12-07** (`1067d550`,
v0.13.1 and 49 fixes after it; first on v0.13.1, `0834472e`, rebased on 2026-12-07) with the
changes that Gustavo Garcia's recompilation projects need, one commit each. It replaces the `recomp` branch (upstream's
nightly of 2026-10-02, `bd833a2`, and 139 changes; its last commit for the games was `78169ba`, plus `ecaea82`), which the
games keep until each one moves.

The changes are brought over one by one in the old branch's order: dropped where upstream already does the same thing,
rewritten where the code moved, ported as they were otherwise. The table below keeps the old branch's numbers so that the
games' notes and NativeXRenderer's decisions still point at the right row. A change ported here becomes a commit of this
branch with the old commit's message brought up to date.

It was the `feat/sdk-0.13` branch until 2026-12-08, when it became this fork's `main` (upstream's v0.10.0, the old
`main`, is the tag `recomp-v0.10.0`'s history). The old line is `ghmetal` (`recomp` before it), kept for the games
that have not moved; no new work goes there.

The first game on it is The Beatles: Rock Band (TBRBRecomp).

## On the nightly of 2026-12-07

The branch moved from v0.13.1 to upstream's nightly of 2026-12-07 (`1067d550`): the SPIR-V translator's fixes (relative
indices bounded, the system constants aligned for the standard uniform layout, which NativeXRenderer's driver fills by
type), a released critical section handed to its queued waiter, a physical heap range released under one lock, STFS
asynchronous reads, every mount built from layers with VFS overlays, `hid.background_input`, tool actions. Where the
ported changes met it:

- **127** (game data overlays): `title.game_overlays` is now a list of upstream's VFS overlays (under
  `title.game_vfs_overlay`), its own `IFileSystem::MergeOverlay` gone with the host provider.
- **94**: `input_background` is an alias of upstream's `hid.background_input` (it was `hid.sdl.background_events`, now
  upstream's own alias of it); the SDL3 driver keeps `gamepad_ignore` and, from 110/114, `gamepad_gameinput`.
- **45, 139**: a device's presses count unless a UI block holds, its release is pending, or upstream's `neutral` (the
  keyboard without focus or capture, a pad without focus unless `hid.background_input`).
- **38/44**: TitleApp's actions run before upstream's `CreateGameSource`.

## What upstream changed that the games see

- **The app**: `rex::app::TitleApp` and `REX_TITLE_APP` replace `ReXApp`; the SDK is a set of modules (DLLs on Windows)
  that a project selects; the GPU, audio, input and UI drivers are chosen by settings (`gpu.driver = d3d12 | vulkan |
  null`).
- **The settings**: `REX_SETTING` in classes that own them, with scoped names (`gpu.xenos.readback_resolve`,
  `apu.max_queued_frames`) and layers (default, title, file, environment, command line, runtime, lock). The cvars and
  their flat names are gone; `REX_SETTINGS().AddAlias` keeps an old name working.
- **The build**: `rexglue_project(<name>)` in the game's CMakeLists.txt instead of `generated/rexglue.cmake`; the game's
  code in an OBJECT library set up with `rexglue_setup_host_library`.
- **Upstream already does**: the masked FP control word, `vpkd3d128`, the idle timers and repaints, the asynchronous
  pipelines without a frame wait, the type-0 register ranges, the GPU driver setting, `XGetLanguage` from
  `kernel.user_language`, the profile in UTF-8, controllers read on several threads, the active device and its pad type,
  the guest object's dereference, STFS under a lock, the Vision camera's exports, overlapped socket calls, the guest
  clock, config files in a folder whose name is not ASCII, the kernel's object references
  and APCs, the runtime DLLs and modules staged when only they changed (the host relinks on them).

## States

- **upstream**: v0.13.1 (or the nightly under it) does it; nothing here.
- **ported**: a commit of this branch.
- **pending**: not brought over yet.
- **pending: NativeXRenderer's driver**: a hook only NativeXRenderer uses. NativeXRenderer becomes a Xenos graphics
  driver of its own (`gpu.driver = native`), and that driver decides the form of each: brought over with it.
- **dropped**: left out on purpose (the reason in the row).

Rows from 138 on are new on this branch: what the old changes need from v0.13.1's code.

## The changes

| # | Old commit | State | Change |
|---|---|---|---|
| 1 | `a636b43b` | upstream | ppc: keep host FP exceptions masked when updating the FPSCR |
| 2 | `0026e6e2` | ported | memory: invalidate GPU copies of newly allocated physical memory |
| 3 | `27d2e5d8` | upstream | codegen: fix vpkd3d128 losing the sign when vD aliases vB |
| 4 | `572b2047` | ported | gpu: gpu_depth_clamp, clamp depth instead of clipping in Z |
| 6 | `bd200032` | upstream | ui: gpu_backend cvar to choose the GPU plugin backend |
| 7 | `452896a0` | upstream | xam: XGetLanguage honors user_language |
| 8 | `72df9ed9` | upstream | core, ui: stop burning CPU while there is no work |
| 9 | `b8917789` | upstream | gpu/d3d12: gpu_async_pipelines_no_frame_wait |
| 10 | `de3a453a` | upstream | gpu: only look up register info for writes when the debug log is on |
| 11 | `c2856d12` | ported | gpu/d3d12: copy runs of used float constants with one memcpy each |
| 12 | `ba271545` | ported | gpu: store side-effect-free type-0 register writes directly |
| 13 | `528d2545` | upstream | gpu: write type-0 shader constant ranges in bulk |
| 14 | `cd5e9b8e` | ported | memory: log guest context on unhandled guest access violations |
| 15 | `5c8a347a` | dropped: no project uses it | gpu: gpu_guest_fps_limit to cap the guest frame rate |
| 16 | `922c804c` | ported | xam: no overrun of the title's buffer in XamUserReadProfileSettings |
| 17 | `7024f9c1` | ported | gpu: skip ownership transfers into render targets a draw fully overwrites |
| 18 | `9f572feb` | ported | gpu: constant full-coverage draws as clears of the owning render targets |
| 19 | `21744e65` | dropped: no project uses it (its texture cache hook kept: see the next row) | gpu: d3d12: keep color resolves as host render target copies (lazy resolves) |
| 20 | `8a616de8` | ported | gpu: pair occlusion query ends with the active begin |
| 21 | `26a59569` | ported | gpu: sample cube maps at a LOD computed in the SPIR-V shader |
| 22 | `8443c9ea` | ported | codegen: keep the return address in the frame when eliding __savegprlr |
| 23 | `698f896a` | ported | gpu: poll WAIT_REG_MEM every 100 us, not every millisecond |
| 24 | `63082119` | upstream | cmake: stage the runtime DLLs and GPU plugins on every build |
| 25 | `bdafbcab` | ported | codegen: keep a share_registers function's registers across calls |
| 26 | `d542e5cf` | by design: NativeXRenderer's driver (its D195) | gpu: optional draw observer in the command processor |
| 27 | `ac4e8afa` | by design: NativeXRenderer's driver (its D195) | gpu: switch to turn host rendering off (sync-only command processor) |
| 28 | `8ff7a968` | by design: NativeXRenderer's driver (its D195) | gpu: a sync-only consumer answers occlusion queries |
| 29 | `acf3cf0b` | by design: NativeXRenderer's driver (its D195) | gpu: a renderer that presents itself reads the guest's gamma ramp |
| 30 | `49ee79b5` | ported | gpu: SPIR-V translator reverts a fractional resolution scale |
| 31 | `677ceef8` | ported: CommandProcessor::OnGuestSignal | gpu: a renderer on its own thread holds the command processor's signals |
| 32 | `886447c8` | ported | gpu: keep SharedMemory::RequestRanges' merged ranges between calls |
| 33 | `8eae8122` | by design: NativeXRenderer's driver (its D195) | gpu: count the guest's swaps, tell a renderer when one executes |
| 34 | `894cc861` | ported | ui: quit prompt offered on the title screen; input: a host input filter |
| 35 | `61ccef74` | ported | ui: quit prompt through a condition, language set by the game |
| 36 | `5a61aaf0` | ported | input: gamepad_remap, a controller's buttons moved to other Xbox 360 controls |
| 37 | `de85e581` | ported | ui: ImGui textures on request, Barlow and a common style for the SDK's dialogs |
| 38 | `7818452f` | ported | achievements: toast and list in the dialogs' style, icons on any drawer, cache for launchers |
| 39 | `8b911bd9` | ported | audio: audio_callback_min_interval_us |
| 40 | `0a3adc6b` | ported | xma: a packet's skip count carries into the next input buffer |
| 41 | `c9bcbd86` | ported | input: gamepad_subtype, a gamepad reported as a guitar or drum kit |
| 42 | `c7fe68ab` | ported | codegen: non_volatile_vectors_as_local |
| 43 | `6d68732f` | ported | xam: signin_ui_cancel |
| 44 | `6be9f6b5` | ported | ui: install_content, a content package installed as the title's DLC |
| 45 | `9e3bff50` | ported | mnk_tap_target: a control the keyboard pad presses as other keys are pressed |
| 46 | `03219c2f` | ported | a guitar's whammy bar at rest until the guitar reports a position |
| 47 | `57597ad0` | ported | profile_root and profile_name, a launcher's profiles |
| 48 | `d3acf886` | ported (with 46) | guitar_whammy_rest, 46's whammy rest only where a game asks |
| 49 | `704a9bd8` | upstream | profile_root in UTF-8, the achievement files through wide paths |
| 50 | `3e4ada31` | ported | the profile follows the controller that starts the game; the others are its guests |
| 51 | `19052996` | ported | guitar_subtype, the XInput subtype reported for a guitar |
| 52 | `c0f5645a` | ported (with 38) | the achievement cache also writes the title's own icon |
| 53 | `0706d3e9` | ported (with 40) | xma: an output buffer whose offsets meet is full only if the decoder wrote into it |
| 54 | `a7540642` | ported (with 40) | xma: a frame whose length straddles an XMA1 packet's end is decoded |
| 55 | `a2fa06a8` | ported | USB microphones answered with the host's recording devices |
| 56 | `d1eb73df` | ported | gamepad_device_subtypes, the XInput subtype of particular gamepads |
| 57 | `2b0e3196` | ported | a gamepad or the keyboard played as a guitar: frets strumming, whammy at rest |
| 58 | `0ba73268` | upstream | the controllers read on several threads at once |
| 59 | `78f84376` | ported | gamepad_device_remap, the layout of particular controllers |
| 60 | `95a42ba7` | ported | whammy bars that rest elsewhere: calibration, a guitar reporting itself as a gamepad |
| 61 | `c57fadb3` | ported | vblank_follows_display, the emulated vertical blank on the display's own |
| 62 | `29a81d06` | ported | audio_keep_time, the silence played for a late frame made up |
| 62b | `fa21e394` | ported (with 62) | audio_keep_time's log line outside the frames' lock |
| 63 | `b4091a55` | ported | audio_thread_priority, the audio threads in "Pro Audio" (MMCSS) |
| 64 | `29c06ff0` | ported | audio_wasapi_exclusive, sound through WASAPI in exclusive mode |
| 65 | `34e1f46d` | ported | NtCancelIoFile succeeds; NtCancelIoFileEx finds nothing to cancel |
| 66 | `6fd5386c` | ported | the device in use by changes; TakeDeviceKindChange for a game's hook |
| 67 | `04f9b256` | ported | Shift, Ctrl and Alt as keys of their own for the keyboard's controller |
| 68 | `4474b94d` | ported | debug_hotkeys, and a key the keyboard's controller plays fires no bind |
| 69 | `a8221050` | ported (with 62) | audio_keep_time never drops a frame the device is about to take |
| 70 | `df341f97` | ported (with 61) | a precise vblank timer; just under a VRR display's top rate |
| 71 | `71362845` | ported | guitar_ps3_protocol, a PS3 Guitar Hero guitar as an Xbox 360 guitar |
| 72 | `0a7c86cc` | ported | gamepad_tilt_calibration, the tilt from any axis or the accelerometer |
| 73 | `bb609c09` | ported | SPIR-V translator reads the resolution scale from the system constants |
| 74 | `4023cbf0` | by design: the app's actions, NativeXRenderer's tool modes (its D195) | ReXApp::OnToolMode, an app's own tool mode before any window or guest |
| 75 | `af2afc06` | upstream | critical_section_spin_us, a guest lock watched before its waiter sleeps |
| 76 | `8feed3a3` | by design: NativeXRenderer's driver (its D195) | sync_only_lean: no shader loads or presenter refresh when the CP only synchronizes |
| 77 | `49f58467` | upstream | GetActiveDevice and DeviceInfo::gamepad_type, for button prompts |
| 78 | `d2df38b0` | upstream | ObDereferenceObject releases by the guest object |
| 79 | `eb1d3eb5` | upstream | STFS under a lock, block lists on first read, runs merged |
| 80 | `b87347b5` | ported | DLC read in place from a list of package files |
| 81 | `20d6f96b` | upstream | exclusive output shared by every audio client, frames mixed |
| 82 | `b42c495d` | ported (with 39) | callback spacing counted from the previous call's start |
| 83 | `28cef617` | upstream | the Xbox Live Vision camera's exports built |
| 84 (its message says 82) | `9982a899` | ported | shared memory requests of valid pages without the global lock |
| 85 | `5fcc8462` | ported | the player's output settings: device, channels, volume, silence in the background |
| 86 | `1e394fc4` | ported | gpu_adapter, the GPU to draw with by PCI vendor and device IDs |
| 87 | `fd94ce3c` | ported (with 56) | gamepad_device_subtypes takes capability flags after the subtype |
| 88 | `899b78c1` | ported (with 31) | the signal gate told which submission each signal came in |
| 89 | `1ab42651` | ported | the profile signed in to Xbox Live with an online XUID |
| 90 | `52966c5c` | ported | the virtual network under XNet |
| 91 | `27f6394e` | ported | Xbox Live's sessions between friends |
| 92 | `e8fbca49` | ported | friends list, invites with a prompt, no ranked matches |
| 93 | `b04ee6de` | ported | online play through Steam: helper process, lobbies, friends, invites |
| 94 | `e2096a89` | ported | Input: two instances on one PC, a controller each |
| 95 | `132c8fd5` | ported | Online play: leaving reaches the friends; invites told when the game allows |
| 96 | `59c369a7` | ported | Online play: an invite is a card, START held to join |
| 97 | `6ffd5a15` | ported | Online play: a closed connection is renewed with an address of its own |
| 98 | `53a53240` | ported | Online play: an invite whose party is gone before the game is told is dropped |
| 99 | `951c8d45` | ported | Online play: the host's port opened on its router by UPnP |
| 100 | `1c5766b1` | ported (with 34) | Input: a host UI's filter sees the controller as held |
| 101 | `9da90892` | ported | Online play through Steam: a friend in this game is listed even when Steam hides its game |
| 102 | `53d80d6b` | ported | Online play: a friend is taken to its host's party once per join |
| 103 | `4348a344` | upstream | UI: the mouse cursor hidden over the game while it is not moved |
| 104 | `e0ac3390` | upstream | graphics: the SPIR-V translator's exponent bias from the fetch constant's word 3 |
| 105 | `5efa0d45` | upstream | graphics: the command processor sleeps when the ring is empty |
| 106 | `e0fb3202` | ported | Online play: XSessionCreate registers the session's key |
| 107 | `c91f26d3` | ported | Sockets: the game is given small positive socket numbers |
| 108 | `d8cf2730` | ported | Sockets: without online play a VDP socket has no network |
| 109 | `829fbd58` | ported | Online play: the game is told when its friends list changes |
| 110 | `6be0f082` | ported | Input: Xbox One guitars through GameInput's raw reports |
| 111 | `5ba98915` | ported | Online play: an accepted invite serves the current join |
| 112 | `51ac6045` | ported | Input: Guitar Hero III's controller layout, played by the game |
| 113 | `3b974bbc` | ported (with 112) | Input: a GH III-layout controller's own buttons in a song |
| 114 | `830bb99a` | ported (with 110) | Input: GameInput's raw reports only with an Xbox One instrument connected |
| 115 | `a3136681` | ported (with 112) | Input: each gamepad's own Guitar Hero III layout |
| 116 | `2f6ca38f` | ported | Graphics: PrimitiveProcessor can skip its next index request |
| 117 | `54c082db` | ported | audio: the volume up to 200 % (apu.volume; upstream stops at 100, so the launcher's values above it were refused) |
| 118 | `b7e00f72` | ported | Kernel: XeKeysSetKey and XeKeysAesCbc keep and use a title's AES keys |
| 119 | `26494135` | upstream | Sockets: overlapped WSARecvFrom and WSASendTo, and WSAGetOverlappedResult |
| 120 | `a125d46c` | upstream | Sockets: WSAWaitForMultipleEvents waits for its timeout and names the event |
| 121 | `8823c730` | upstream | Audio: the game told the speakers it plays on |
| 122 | `10a7a7cf` | ported (with 61) | Display: refresh rates up to 1000 Hz, the vblank spin a quarter of a tick |
| 123 | `cd2bb217` | upstream | Clock: the guest's clock no longer gains on the host's |
| 124 | `a764adcd` | ported (with 62) | Audio: a gap in the device's own output is made up |
| 125 | `a9a11b99` | ported (with 112) | Input: the keyboard's pad on Guitar Hero III's controller layout too |
| 126 | `9c636cf5` | ported (with 112) | Input: the keyboard on GH III's layout also when it is reported as a gamepad |
| 127 | `4e91e3a8` | ported | Filesystem: game data overlays |
| 128 | `ad3d1941` | ported | XAM: an on-screen keyboard for XamShowKeyboardUI |
| 129 | `cab9dfc7` | ported (with 80) | Content: downloadable content read in place also takes saved games |
| 130 | `da8ab544` | ported | XAM: XNetRandom returns random bytes |
| 131 | `411cbe3a` | ported (with 55) | Audio: a USB microphone's backlog kept at least 40 ms |
| 132 | `3d9fa372` | ported (with 55) | Audio: USB microphones recorded as a raw stream |
| 133 | `31d39939` | ported | Net: without online play, a socket bound to every network takes the loopback |
| 134 | `5aa58df0` | upstream | Graphics: the "invalid" texture fetch constant line is a debug line |
| 135 | `c84e35c7` | upstream | Core: config files and the log in a folder whose name is not ASCII |
| 136 | `78169ba3` | upstream | Kernel: object references and APCs as a game's completion routines need them |
| 137 | `ecaea82a` | ported (with 71) | input: leave out a D-pad left held since a controller connected (PS2 guitars) |
| 138 | new | ported | platform: SleepOnTimer, a sleep on the high resolution timer without SleepFor's spin |
| 139 | new | ported | input: ReleaseUIBlock without the input lock (the UI thread and a pad read waited for each other) |
| 140 | new | ported | graphics: a texture cache loads a texture from a host resolve copy (TryLoadTextureDataFromResolveCache; from change 19, for NativeXRenderer) |
| 141 | new | ported | settings: the games' old names of SDK 0.13's renames as aliases (vsync, gpu_backend, the resolution scale, anisotropic_override, ..., user_language); SettingsRegistry::SetAliasNotices |
| 142 | new | ported | ui: a title's own menu, a panel at the window's right edge opened by holding BACK for 2 seconds where the title allows (IUISystem::SetGameMenu, `ui.game_menu`); a shorter press handed back to the title on its release (IInputSystem::HostFilterResult: hide and add) |
| 143 | new | new | gpu: the command processor keeps the guest physical address of the type-3 packet it executes (packet_address(); change 26's address, for NativeXRenderer's observer, its D200) |
| 144 | new | new | codegen: a midasm hook may take r1 again: it gets r1 as it was before the hook call moves r1 under the red zone (a copy, in a block of the hook's own); upstream's check refused it (Guitar Hero: Warriors of Rock's 13 hooks that read the guest's stack frame) |
| 145 | new | new | settings: two more old names the games' launcher writes: d3d12_allow_variable_refresh_rate_and_tearing as gpu.d3d12.allow_tearing, resolution_scale ignored (both axes' scale before 0.13; the launcher writes 1 beside draw_resolution_scale_x/y) |
| 146 | new | new | codegen: a midasm hook that takes r1 writes it back: after the call r1 is the hook's copy (change 144 gave the hook a copy and added the red zone back, so a hook that moves r1 to a stack of its own, as Guitar Hero: Warriors of Rock's depth sort past 999 entries, was not heard and the sort overran its 8 KB frame) |
| next | new | new | hid: buttons for songs for every instrument (hid.song_binds_every_instrument, off by default): a gamepad or the keyboard playing guitar plays a song on its own buttons on Guitar Hero III's layout (gh3) or strummed as an Xbox 360 guitar (strum, gamepad_guitar_layout / keyboard_guitar_layout; hid.sdl.gamepad_strum_song_binds), one playing drums as an Xbox 360 drum kit (gamepad_drum_song_binds); the keyboard's song keys apart from the menus' (hid.keybind_song_*, keybind_drum_*, keybind_song_only); song actions strum_up, strum_down, tilt (a button, or a calibrated tilt), kick; a whammy bar on a button swings between 55 and 100 % while held (WhammyFromButton) so that a title counts it moving; a calibrated bar or tilt feeds the song's state, and only a bar found resting at -32768 (PadDevice::whammy_rests) keeps a gamepad off Guitar Hero III's layout. IInputDriver::GetDeviceSongState takes the SongMode. |
| next-2 | new | new | filesystem: a folder's children indexed by their name in ASCII lower case (Node::index_), so GetChild no longer searches them one by one; mounting a folder of n files was quadratic (Guitar Hero: Warriors of Rock's own songs, 4 files a song in one folder: 6.7 s at 10,000 songs, 1.2 s with it) |
| next-3 | new | new | hid: GetStateForUI never waits for the input lock (the last state given again while it is held): the on-screen keyboard's dialog read the pads on the UI thread while a title thread held the lock in GetState and waited for the UI thread to pump SDL's events, and both waited for good (Guitar Hero: Warriors of Rock froze with the keyboard open) |
| next-4 | new | new | ui: the SDK's dialogs in GXNova's look (the games' launcher): Manrope for the text, Unbounded for titles, JetBrains Mono for labels (resources/fonts, OFL; DialogFont kBold, kTitle, kMono added, Barlow Condensed kept for narrow keys), DialogStyle's colors its warm dark glass with the game's accent; the game menu (change 142) drawn as the launcher's Customize pages: group titles (GameMenuRow::kGroup), a dot and X for a value other than the default (default_index), chevrons, the value held by A in an accent pill, a main button (primary), a picture beside a choice (picture, PNG), a line above the title (GameMenuPage::eyebrow), how much the game is dimmed (GameMenuConfig::dim), the card's word (card_label), and hold_seconds = 0: the button's press opens the menu where the title has no use for it (GH Warriors of Rock's pause) |
| next-5 | new | new | online: a block of data of the app's own (up to 16 MiB) given whole to every peer of the title (IXAMOnline::SetTitleData, GetTitlePeers; src/xam/online/title_data.h): each title announces its block's hash and size on control channel 2 and the receiver asks for the pieces it lacks, so lost frames are asked for again; GetTitlePeers tells who is in a session with the title from who is only connected. Guitar Hero: Warriors of Rock's list of the player's own songs, told by their notes. IXAMOnline is at version 2. |
| next-6 | new | new | kernel: a guest thread asking for THREAD_PRIORITY_TIME_CRITICAL (XAPI passes it to KeSetBasePriorityThread as 16) gets the host's time-critical priority, also while ignore_thread_priorities is on (runtime.time_critical_threads, on): the scale before left 16 at normal. XAudio2 creates its processing thread time critical and the audio worker waits for its pass every 5.3 ms frame (Guitar Hero: Warriors of Rock mixes FMOD inside it); held to four efficiency cores at half their clock the worker waited a median 9.7 ms per 5.3 ms frame (max 20), time critical 3.3 (max 7.2), and no audio_keep_time drop came (6 in 75 s before). A thread set back below 16 returns to normal. |
| next-7 | new | new | hid: hid.sdl.gamepad_remap and gamepad_device_remap move the D-pad's directions too (controls dpup, dpdown, dpleft, dpright; their own directions by default): a Wii guitar through a raphnet adapter strums on buttons its mapping may not put on the D-pad, and the strum is the D-pad in the menus (GHWoRRecomp issue #19). Unit test `[sdl3]`. |
| next-8 | new | new | hid: a PS4 or PS5 Rock Band guitar SDL 3.4 reads through its PlayStation drivers (the Mad Catz Stratocaster and PDP Jaguar dongles, the PDP Riffmaster, CRKD's) plays as an Xbox 360 guitar: its tilt the accelerometer's X (the report's byte over 255 times g; by default 0 level to 0xD0 of 255 tilted, kPsGuitarTilt, a calibration wins), and its pickup selector (the right stick's Y, the tilt axis), right shoulder (SDL's tilt past 0xF0) and left trigger left out, as the Xbox One guitars read through GameInput (GHWoRRecomp issue #23). Not tried on the hardware. |
| next-9 | new | new | xam: IAchievementManager::RegisterUnlockCallback, called for every new unlock, notified or not, once it is saved (an unlock already held or of an unknown achievement calls nothing): for what follows the unlocks outside the title. Guitar Hero: Warriors of Rock copies the profile's unlock file where RecompLauncher looks for it (its issue #24), and RecompLauncher's Recomp Achievements bridge needs it. A callback's guard (this one's and RegisterNotificationCallback's) dropped after its manager does nothing: a title's XAM state, the manager with it, goes when the title unloads, before an app's OnShutdown (the guard had erased from freed memory: GH WoR crashed at its exit). Unit tests `[achievements]`. |
| next-10 | new | new | ui: ui.achievement_toasts (on): false shows no card when the title unlocks an achievement (the list, F7, stays), for a launcher that shows its own: Guitar Hero: Warriors of Rock sets it off when RecompLauncher started it (RecompLauncher toasts every unlock it reads, and both were shown). |
| next-11 | new | new | hid: hid.sdl.poll_rate_hz (0, off; up to 1000): a thread reads the controllers that many times a second (SDL_UpdateJoysticks, which SDL allows from any thread; paced by SDL_DelayNS's high resolution timer), so each change reaches the driver stamped with the time it was read instead of at the title's next read. For now it only measures (InputTiming, hid/sdl3/input_timing.cpp): every 30 s of use the log gives each controller's report gaps, how long a press waited for the title's read, the presses and releases the title never saw (a strum pressed and let go between two reads), the reads that found two or more changes, the switches' bounces, and the thread's cost. The title's input is the same. Step 0 of reading input apart from the frame rate (Guitar Hero: Warriors of Rock's local_docs/181). |
| next-12 | new | new | hid: hid.sdl.debounce_ms (0, off; up to 30): a button's change that comes that soon after its last applied one waits, and once the time has passed the button takes the controller's state (SettleLocked, at each read): a switch's bounce (a change undone in the next report) never reaches the title, and the first change of each press and release is not delayed. hid.sdl.min_press_ms (0, off; up to 50): a press shorter than that is held until then, so that a title reading once a frame sees it. The buttons as reported are kept apart (raw_buttons) from those applied (physical_buttons). InputTiming's log line gives the changes undone within 5, 10 and 20 ms by button and what both held back. A read with hid.sdl.poll_rate_hz sees every one-report bounce, which a read once a frame saw only when it fell inside it (Guitar Hero: Warriors of Rock's local_docs/181: a wired Xbox 360 guitar bounces once or twice a minute). |
| next-13 | new | new | apu: apu.health_log (off): the log says where a cut in the sound comes from (src/apu/audio_health.h). Short holes (up to 213 ms of silence between loud blocks), dips of 20 dB for one block and repeated blocks in the title's own mix, told apart by whether its frames were there, and in what the device was given; the title or the device more than 60 ms late; the first 80 one by one, a count every 30 s with sound. The audio threads only count, the mix thread makes and logs the lines. The XMA decoder's worker logs the kicks' time and how many found nothing to decode (XMAContext::WasStarved). Also, always: a line when a guest thread gets the host's time-critical priority (next-6). For players' reports of cuts the logs said nothing about (Guitar Hero: Warriors of Rock's local_docs/178); unit tests `[apu]` |
| next-14 | new | new | codegen: fmadds, fmsubs, fnmadds and fnmsubs through rex::ppc::MultiplyAddSingle (include/rex/ppc/fpu.h) instead of std::fma. Built for x86-64-v2, std::fma is a call into the C runtime, which computes it in software on a processor without FMA3 (Intel before Haswell, 2013): 27 ns against 3 on the same PC with the runtime's FMA3 switched off. The product of two singles is exact in f64, so a * b + c rounds once and gives the same bits; a wider factor still takes std::fma, and so do the double forms. Guitar Hero: Warriors of Rock's mix (FMOD inside XAudio2's thread, 1,287 such instructions) took five times as long there and came late all along a song: the players' cuts on an i5-2400, i7-2600 and i7-3770. Unit test `[ppc]`. apu: apu.health_log's count every 30 s also gives the periods with no frame and the silence keep_time has not made up: a mix late all along left no hole apart, and the line said 0. The `[apu]` health tests named a macro that does not exist and did not compile |
| next-15 | new | new | hid: the PS4 Rock Band guitars' USB IDs (Mad Catz Stratocaster's dongle 0738:8261, PDP Jaguar's 0E6F:0173, PDP Riffmaster's 0E6F:024A, CRKD Gibson SG's 3651:1500 and 3651:5500) named as PS4 controllers in SDL_HINT_GAMECONTROLLERTYPE before the gamepads start (a player's entry for one is kept): SDL's PS4 driver took another vendor's controller only after Sony's third-party feature report answered, and the Stratocaster's dongle did not, so SDL left it to DirectInput without a mapping (GHWoRRecomp issue #23). SDL's own source unchanged. One SDL then reads as a plain PS4 controller plays as an Xbox 360 guitar: its whammy bar (byte 44 of report 0x01) and tilt (byte 45, the tilt source of the Xbox One guitars' byte, 0 level to 0xD0 by default) read by the driver through a second HID handle (SDL_hid_open_path), L3 (the solo frets' flag) left out. A joystick without a mapping is logged with its IDs, GUID and path. Not tried on the hardware. |
| next-16 | new | new | hid, ui: the players take their places on a title's main menu (interfaces IInputSystem 16, IUISystem 9). IInputSystem::OfferPlayers, called each frame of that screen: Start on a controller without a place gives it the lowest free user (its controller and the one there change users, the primary press window's swap for any user; a fifth controller joins too), and only user 0 drives the title, the others read at rest; with join false (a submenu) only that. A place is kept until SetPlayerJoined takes it or it is offered with no controller; user 0 leaves its own as well, and until the next Start takes it (from a player with another place too, who moves) nobody drives the title (IsKeptFromTitle); GetPlayerPlaces gives them without the input lock. SetKeyboardApart: the keyboard's pad as a user of its own (an ordinal like a controller's) rather than user 0's second device: of the two the one last used stays, and without a controller for user 0 it goes back by itself. IUISystem::SetPlayerBar and OfferPlayerBar: the four cards at the window's bottom (PRESS START on a free one; the name, what it plays with and BACK on a taken one), and each player's own panel over its card with BACK held for a second (Leave, and the keyboard's row for user 0), the title and the other players going on. The panel shows the title's own rows first (PlayerBarConfig::rows, GameMenuRow: left and right step, A lists the values, X the default one; closed once it closes), with small pictures beside the values (GameMenuRow::value_picture; read and shrunk on a thread, PNG, JPEG, BMP and TGA). IUISystem::IsPlayerPanelOpen: for a title that leaves an idle menu. GameMenuConfig::opening: which user opened the game menu, before its page is built. A second menu of the title's, for its settings (IUISystem::SetSettingsMenu, OpenSettingsMenu, CloseSettingsMenu, IsSettingsMenuOpen): a page with sections (GameMenuPage::sections) takes the whole window, with each row's help and when it applies. GameMenuPage::left: the panel at the window's left edge. A choice's long value is cut before its label. GameMenuConfig::button may be several buttons held together: those the title names (withheld) wait 120 ms for the others before the title reads them; card_small: the hint's card small in the top right corner; ready and ready_button: the title is made ready (paused by its own START) before the menu covers it. kernel.guest_names: the names of users 1-3 as guests. Nothing changes for a title that never offers. Unit tests [hid], [player_bar] and [game_menu]. Guitar Hero: Warriors of Rock (feat/player-slots). |
| next-17 | new | new | ui: a press that the settings menu holds back while it waits for its other buttons (GameMenuConfig::withheld, 120 ms) and that is let go before then goes first to the game menu that opens at the press (hold_seconds 0) and to the invite card, then to the title. Only the title read it: in the pause of Guitar Hero: Warriors of Rock a short BACK resumed the song instead of opening the highway's panel, and a short START reached the title under the invite card. A menu that waits for a hold, and the players' bar, still leave a press that short to the title. Unit test [game_menu]. |
| next-18 | new | new | hid: a button still held when a UI block ends (ReleaseUIBlock), or the Start that takes user 0's place (OfferPlayers), reads let go for the host input filter too until released (State::held_over). It was hidden from the title only: when the title had not read the pad since the press, the settings menu saw a new START, held it back while it waited for BACK and handed it to the title. In Guitar Hero: Warriors of Rock's song search the START that accepts the on-screen keyboard also chose the first song found. Unit tests [hid] and [game_menu]. |
| next-19 | new | new | hid: MIDI drum kits (hid.sdl.midi_drums, empty by default: nothing is looked at; Windows, WinMM). Each kit of the setting that is connected is attached to SDL as a virtual controller of the drum kit type with an Xbox 360 Guitar Hero kit's buttons and velocities (src/hid/sdl3/midi_drums.cpp), so the driver reads it as any controller; its input and the setting's text are in midi_input.cpp, without the SDK or SDL, which a launcher compiles for its page of the kit. A hit is held 20 ms, its button up 17 ms before the lane's next one, two hits of a lane within 30 ms are one, hits weaker than least (10) left out; the log's [midi] lines have the inputs, each note the first time and the totals. A kit has no buttons for menus: PadDevice::with_keyboard puts it on user 0 as it connects (the pad there takes its place) with the keyboard's pad beside it, which cannot be told apart from it then, reports a drum kit too and keeps the menus' keys in a song. The link audit lets rexhid-sdl3 link winmm. Tried with a pretend MIDI input; a real kit to come. Unit tests `[hid]`. |
| next-20 | new | new | audio: apu.usb_microphone_in_turn (off): a USB microphone's read ends only once the title has taken the one before it (asked for another). The Guitar Heroes keep two reads of 8 ms and look at the first one first at each audio pass (Warriors of Rock's sub_82438300); a PC device hands over 10 ms at a time, so every 40 ms two ended together, the older in the second place, and the voice's 8 ms pieces were swapped: some 75 cuts a second in the singer's voice (GHWoRRecomp's players; measured in one's video), and in what the pitch detector hears. The read that waited ends on the title's own thread as it asks for another, and the microphones' thread takes apu.thread_priority: with every core busy, waiting for that thread alone lost 7 to 20% of the voice; now none (99.6% heard, no cut, in 8 runs of 4 s). Not for Rock Band, whose reads end in a completion routine, in order. Unit test `usb_microphones_test.cpp`. |
| next-21 | new | new | hid: hid.guitar_subtype = -1 (0 still the default): an Xbox 360 guitar told as Windows tells it. SDL gives every guitar one joystick type, so the driver says 6 for all of them; SDL keeps the XInput subtype in the last byte of an XInput pad's GUID, and a Guitar Hero guitar (7) is told as one, a Rock Band one (6) as before. The alternate guitar also gets the capability flag 0x0001: Guitar Hero World Tour's engine takes it for the touch slider (Warriors of Rock's sub_823CF718 reads the left stick's X as the slider only from a 7 with that flag), and Windows leaves it out (0x0006 from a World Tour guitar through the wireless receiver). A Guitar Hero guitar without a slider gets it too: its axis stays at 0, not touched. Tried in Warriors of Rock with a wireless World Tour guitar. Unit test [hid]. |
| next-22 | new | new | hid: a drum kit's strengths. A guitar's whammy bar at rest (hid.gamepad_whammy_rest, -32768 on the right stick's X) is not put on the merged state while the device in the player's hands is a drum kit, or told as one: a kit has the strength of yellow and blue on that axis, and the keyboard's pad and the pad nobody plays, which share user 0 and which a title may tell as guitars (hid.gamepad_subtype), made yellow always 0 and blue always 128 (GHWoRRecomp's docs/technical/midi-drum-kits.md). MIDI kits (next-19): the vertical sticks start with no strength (SDL's 0 read as 255 on four lanes until each stick's first hit), and a hit's strength stays until the lane's next one, 100 ms at most, apart from its button's 20 ms, which a title below 50 FPS could miss. Unit test `[hid]`. |
| next-23 | new | new | gpu: gpu.xenos.fast_pixel_shaders (on; SPIR-V, the Vulkan driver and NativeXRenderer): pixel shaders without the parts of the Xenos emulation that cost an Intel UHD 630 the most. The check that gives 0 for 0 * infinity is kept only where an operand may be infinite or NaN (FiniteValueTracker: rcp, rsq, log, exp and what comes from them; a saturated value and a vector over its own length are finite; interpolators, constants and texels are taken as finite), multiplications and additions may be fused, and 2D textures with a computed LOD take an implicit LOD and a bias in place of explicit gradients. Vertex shaders, and pixel shaders that write depth or export to memory, are unchanged; with loops or jumps only the fusing applies. Guitar Hero II's first song at 720p on that GPU: 22.7 -> 18.8 ms a frame. A driver that makes its own translators passes the setting with SPIRVShaderTranslator::SetFastPixelShaders (off there by default). Unit tests [gpu]. |
| next-24 | new | new | gpu: DrawExtentEstimator for a renderer that asks whether a draw covers its whole target (NativeXRenderer's D-next-13 and D-next-14). GetCoverageRectangle takes check_facing: with face culling on, the side the primitive shows decides, where before such a draw was never proven (Guitar Hero II culls back faces in its full-screen passes). GetCoverageCoordinates gives the coordinates an interpolator has across the rectangle proved. The SDK's own drivers do not ask for either, so nothing changes in them. Unit test `draw_extent_estimator_test.cpp` [gpu]. |
| next-25 | new | new | gpu: more of gpu.xenos.fast_pixel_shaders (next-23, the same setting and the same shaders). What depends on a texture's fetch constant alone (the reciprocal of its 2D size, its LOD bias, its exponent) comes from the system constants, computed once a draw: `SystemConstants::texture_fetch_values`, and `texture_results_scaled`, a bit per texture whose results are scaled at all, so the others skip it. The last two members, declared only in fast pixel shaders. **A driver that calls SetFastPixelShaders has to call `SystemConstants::SetTextureFetchValues` for each texture of a draw**, after its texture_integer_scale_bits (the Vulkan driver and NativeXRenderer do). rcp, rsq, sqrt, log and exp are rounded to the same bits with fewer operations: of all the floats, only the 4 within half a step of the largest one (they become infinite) and 2 signaling NaNs differ. Vertex shaders are not changed by a byte. Guitar Hero II's first song at 720p on an Intel UHD 630, with NativeXRenderer: 14.2 -> 10.7 ms a frame. Unit tests [gpu]. |
| next-26 | new | new | filesystem, kernel: kernel.stream_read_ahead_mb (8; 0 off): a game file read in order with pauses between is read ahead on another thread (IFileSystemFactory 4, `StandardMounts::stream_read_ahead`). A title may read its music on the thread that draws: Guitar Hero II asks for 64 KB every 1.6 s there. When that read reaches a hard disk that stopped meanwhile (after about 2 s without use on a laptop's Seagate ST1000LM035), it takes 90 to 100 ms, and 335 ms after some 10 s: the frame waits. A stream is a read that goes on where an earlier one ended, after a pause of 100 ms or more, twice in a row; the next 8 MB are then read through a second handle and dropped, so that they are in the host's file cache, and again each time half of them is used. A load, whose reads have no pauses, is left as it was; when it ends (no read for 200 ms), the next 256 KB of each run of reads it left are read at once, while the disk still turns: a song's first blocks are read in the load and the next one 12 s after it, before any pause told the stream from the load. For a game in a folder, not in a disc image or a package. Measured with one block of a song missing from the cache: that read 8.0 ms without it, at most 0.16 ms with it; after other files had filled the host's cache, the song's first read after the load 101 ms before the part at a load's end, at most 0.10 ms in 5 runs with it. Unit test `read_ahead_test.cpp` [filesystem]. |
| next-27 | new | new | gpu: more of gpu.xenos.fast_pixel_shaders (next-23, next-25; the same setting and the same shaders). (1) The results of rcp, rsq, log and exp that can be infinite but not NaN are held to +-2^63 where they are computed (`FiniteValueTracker::kHeldMaximum`), so the multiplications that read them need no check for a zero operand: 0 times the held value is 0, and any other product is as good as infinite. FiniteValueTracker follows which values cannot be negative (saturated, absolute, squares, their sums and products) in place of the lengths of vectors: rsq, sqrt and log of what may be negative may still be NaN and keep the check, as do the clamped forms (rcpc, rsqc, logc). The rounding of a result known to be finite takes 3 operations fewer. (2) tfetch3D: whether the texture is 3D or stacked comes from `SystemConstants::textures_3d`, set by SetTextureFetchValues, so that a driver can fix it for a draw, with the reciprocal of the width and height; and a computed LOD is an implicit one with a bias, as for 2D textures. Intel's driver counts for Guitar Hero: Warriors of Rock's costliest stage shader 2178 -> 1154 cycles, its ambient occlusion 1842 -> 1216. Unit tests [gpu]. |
| next-28 | new | new | gpu: gpu.xenos.fast_vertex_shaders (true), what next-23, next-25 and next-27 do for pixel shaders, for vertex shaders, without changing a result: the depth of one pass has to match another's, so no operations are fused and rcp stays infinite. (1) The check for a zero operand only where FiniteValueTracker finds that a value may be infinite or NaN (`Reset(false)`: rcp may be; what a vertex buffer holds counts as finite). (2) Each vfetch is checked against the end of its buffer once, on its last word: one that begins in the buffer and runs past its end reads 0 whole, where each word outside read 0. (3) The byte order of each vertex buffer comes from `SystemConstants::vertex_fetch_endians`, the last member, declared only in these shaders, which a driver can fix for a draw. **A driver that calls SetFastVertexShaders has to call `SystemConstants::SetVertexFetchEndian` for each vertex buffer of a draw** (the Vulkan driver and NativeXRenderer do). Vertex shaders with memexport stay as they were. Intel's driver counts, with NativeXRenderer's specialization, for the vertex shaders Guitar Hero: Warriors of Rock draws most 2618 -> 1475, 692 -> 357, 615 -> 288 and 432 -> 233 cycles; a song at 1080p on an Intel UHD 630 15.88 -> 14.98 ms a frame (the same 29 seconds of both runs). Unit tests [gpu]. |
| next-29 | new | new | gpu: more of gpu.xenos.fast_pixel_shaders and gpu.xenos.fast_vertex_shaders (next-23, next-25, next-27, next-28; the same settings). (1) A fast pixel shader has no `NoContraction` at all (`SPIRVBuilder::SetContractionAllowed` for the whole translation, not only for the ALU instructions). Intel's driver (27.20.100.9664) fuses no multiplication with an addition in a shader that has a single operation marked so, wherever it is, not even an explicit `Fma`: Guitar Hero: Warriors of Rock's costliest stage shaders 1154 -> 922 and 1109 -> 869 cycles, its final composite 432 -> 375. The fragment shader interlock path keeps it: the depth it computes has to match. (2) rcp, rsq, sqrt, log and exp are rounded as the Xenos rounds them only where `ExactResultFinder` finds that a decision hangs on the result: comparisons, floor, trunc, frc, cube, kill, the predicate, a0, texture coordinates, the first color's alpha. One that only goes into a color keeps the host's bits. For shaders without labels. The same two shaders 922 -> 834 and 869 -> 788. (3) A fast vertex shader checks a whole vertex against the end of its buffer, where next-28 checked each fetch: one that runs past the end reads 0 whole. A buffer some fetch of which reaches out of its vertex keeps a check per fetch. **A driver whose shared memory buffer has `kSharedMemoryZeroDwords` zeros after guest memory can say so with `SetSharedMemoryZeros`**, and one check a vertex then selects its address; without them each fetch checks the vertex's last word (NativeXRenderer has the zeros; the Vulkan driver does not). (4) There the 8-in-32 byte order is undone with two rotations, the same bits. The stage's vertex shader 2367 -> 1767 cycles. A song at 1080p on an Intel UHD 630, with NativeXRenderer: 14.98 -> 14.41 ms a frame with (1), (3) and (4), and 0.27 ms less with (2). Unit tests [gpu]: `exact_result_finder_test.cpp`, `spirv_translator_test.cpp`. |

## Working on this branch

- **A change**: commit it on `main` with a message that explains it (author
  `Gustavo Garcia <44309076+ElGuslml@users.noreply.github.com>`), set its row here, push when Gustavo says so, then
  move each game's `thirdparty/rexglue-sdk` submodule to the new commit and test it there.
- **Debug instrumentation** never goes on this branch: keep it on a local branch on top of it.
