# Technical Notes — Gloria in Excelsis Deo (CN)

## Analyzed build

- **Game / Platform / Region / Build**: *Her Knights: Gloria in Excelsis Deo* (`그녀의 기사단: Gloria in Excelsis Deo`), Win32 x86, Korean v4.0.0 (2005 re-release, Byulbram Creature).
- **Input manifest**: [manifest/inputs.json](manifest/inputs.json)
- **Primary executable**: `hergloria.exe` (1,428,992 bytes, SHA-256 `13fb74e21ac31ce7cd16f56ba3843eb448778b723672f4f1baf0b4bfaf7f43c8`, Borland Delphi 32-bit PE).
- **Patched build (what the package installs)**: v4.0.3 = official 4.0.1–4.0.2a patches + the community 4.0.3 fix set (`patch\history.txt`: save/restart crash, voice option, game over without knights, bow range, 200+ script flag/branch fixes, restored cut dialogue). `hergloria.exe` is recompiled (1,430,528 bytes, SHA-256 `f53cd71a…69ed`): code moved, BSS globals shifted (+0x102C4 for the config record), IAT slots moved. The build overlays `patch\` (local only, not committed) on the CD files and ships its exe, `Gogma.dat` and data.
- **Addresses**: the engine findings below were made on v4.0.0 and keep its addresses; the runtime patch table further down lists the v4.0.3 addresses actually patched. The DLL reads the config record through the DATA cell `[0x00541BEC]` and the camera through `[0x00541C50]` / `[0x00541BC8]`, which are the same in both builds.
- **Dialogue portraits**: the engine blits faces from `data\FACEBMP.bmp` (200×200 cells) / `FACEBMP2.BMP` (120×120, mirrored) to the bottom corner (`0x004B84E7` in v4.0.0), but the CD ships both as all-black placeholders. The package installs the full portrait sheets when they are found in the repo root or `patch\data\`.

## Resource inventory (initial)

| Resource | Content | Encoding / Format | Scope | Evidence |
|---|---|---|---|---|
| `data\*.sm` (285 files) | Story scripts, dialogue (`대사준비`), screen text (`direct hangul ex`, `print hangul`), script logic & variable names | Plain text CP949 (`SMgal` script) | Display strings only (preserve Korean script keywords, variable names, WAV/JPG/script filenames) | `verified` (`prologue.sm` inspected) |
| `data\B.smi` | Opening AVI (`OPENING.AVI`) subtitles | Plain text CP949 SAMI | Visible cues only | `verified` |
| `hergloria.exe` | Hardcoded UI strings, error messages, menus | Delphi `AnsiString` literals (CP949) & DFM `.rsrc` | UI & system messages | `verified` |
| `data\*.dat` (92 files) | 16-bit RGB565 sprites (`ITEM.DAT`, `HERBOYS1/2.DAT`, `SMGAL.DAT`, `FACE.DAT`, etc.) | Custom binary sprite banks | Inspect for UI/image text | `high_confidence_deduction` |
| `data\*.bmp`, `*.jpg` | Backgrounds, title screens, UI graphics | Standard BMP / JPG | Inspect for image text | `unverified_hypothesis` |
| `data\*.wav` (1,686 files) | Voices & SFX (installed from CD1 `Setup_Gloria.exe`) | WAV; many filenames are Korean CP949 | Do not translate filenames; fix mojibake extraction under non-Korean Windows | `verified` |

## Verified engine findings

### 1. Installer & CD layout (`verified`)
- `V:\Setup_Gloria.exe` and `W:\Setup_CD2.exe` are **InstallFactory** (`IFAH`/`IFFH` + raw Deflate) self-extracting archives.
- CD1 installs `data\*.wav`, `data\OPENING.AVI`, `savedata\`, and `linker.exe` (`2번 CD를 넣어주세요`).
- CD2 installs `hergloria.exe`, `SMSound.dll`, `linker2.exe` (`3번 CD를 넣어주세요`), and all scripts/maps/sprites.
- `W:\HERBOYS.DAT` and `W:\RESRC1.MEM`..`RESRC14.MEM` are byte-identical to `X:\`.
- Running `Setup_Gloria.exe` under Japanese Windows (CP932) corrupts Korean `.wav` filenames on disk (7 files even lose their `.wav` extension because a Shift-JIS lead byte consumes `.`).

### 2. CD check & CD-Audio (`verified`)
- `0x004788EC` (`FindCDDrive`) scans `'A'`..`'Z'` via `GetDriveTypeA`, returning the first `DRIVE_CDROM` (`5`) drive letter (or `0` if none).
- `0x0047E279` stores the return value into `g_cdDriveLetter` (`0x00632F18`) and checks `'A'..'Z'` at `0x0047E287..0x0047E28B`. If invalid, it shows `그녀의 기사단 2번 씨디를 넣어주세요.` / `Please insert Her Knights CD-2` and aborts startup.
- `0x00478A70` (`PlayBGM`) is the only other reference to `0x00632F18`. If `g_cdDriveLetter` is outside `'A'..'Z'`, it safely skips MCI `dtCDAudio` playback without error.

### 3. Modern Windows DirectDraw compatibility (`verified`)
- `hergloria.exe` calls `IDirectDraw2::SetDisplayMode(w, h, 16, 0, 0)` at `0x00479A13` (errors with `16bit 모드 실패` on failure) and checks `GetPixelFormat` for RGB565 (`0xF800`) or RGB555 (`0x7C00`) at `0x0047A2FE..0x0047A329`.
- In windowed mode (`[0x0054ADA0] == 0`), `0x0047CE39` checks `GetDeviceCaps(hdc, BITSPIXEL) == 16`, failing with `창모드는 하이컬러 모드에서만 사용가능합니다.` on 32-bit Windows 10/11 desktops.
- Solution: Custom lightweight 16-bit RGB565 `ddraw.dll` (`src/gloria_ddraw/ddraw_wrapper.cpp`) backed by top-down `BI_BITFIELDS` RGB565 `CreateDIBSection` surfaces with aspect-ratio-preserving `StretchBlt`, resizable window, `Alt+Enter` borderless fullscreen, and `Gloria_MapCursorPos` exported for `GetCursorPos` scaling. Verified in-game (windowed, maximized, and `Alt+Enter` fullscreen).
- Edge scrolling: the field scroll (`0x004BB049..`) only fires at `x<=0`, `x>=639`, `y<=0`, `y>=479`. With letterboxing or a window the real cursor leaves the client area before reaching the last row, so `Gloria_MapCursorPos` clamps a cursor up to 64 px outside the picture onto its edge.
- Keyboard mode: the game hides the system cursor and draws its own pointer sprite. A key press (`PeekMessageA` `WM_KEYDOWN`) enters keyboard mode, and the two sprite routines skip the sprite drawn exactly at the last mapped cursor position; mouse movement over 2 px or a click leaves it.
- Presentation: the 640x480 frame stays the engine's internal resolution. `ddraw.dll` makes the process per-monitor DPI aware (V2, before the form exists; `WM_DPICHANGED` resizes the window) and presents through Direct3D 11 loaded at run time (`d3d11.dll` + `d3dcompiler_47.dll`, flip-discard swap chain, Alt+Enter left to the window procedure). The pixel shader scales with anti-ringing Catmull-Rom plus clamped unsharp mask (`sharp`, default), bilinear (`smooth`) or sharp-bilinear (`pixel`). Any Direct3D failure falls back to the GDI `HALFTONE` path. Writes to the primary surface are presented at most every 6 ms; a window timer presents the last one. `gloria_video.ini` (shipped from `src/gloria_ddraw/`, installed next to the exe only when absent, removed on uninstall): `[Video] Filter=sharp|smooth|pixel|gdi`, `Sharpness=0..100`, `HDText=1|0`.
- HD text: `version.dll` brackets every string it draws (`ExtTextOutA` / `DrawTextA` hooks) with `Gloria_TextBegin` / `Gloria_TextEnd` (`src/gloria_ddraw/gloria_hdtext.h`). When the DC belongs to a ddraw surface, the pixels under the string are stored before and after drawing together with font, colours, alignment and the draw call. Opaque 1:1 blits carry the records to the destination and drop the ones they cover; `Flip` copies them. On present, records are checked newest first: a record counts only when every pixel it covers still equals its "after" state, except inside the area of the engine's own pointer sprite (fades, overlapping windows or partial redraws drop it, and the original low-res pixels are shown). The "before" pixels are put back where "after" is still on screen; pointer pixels go into an occlusion mask so the HD string is not drawn over the pointer. The cleaned frame is upscaled and the strings are redrawn at window resolution (font height, positions and the black outline scaled) into a premultiplied layer, drawn once on black and once on white to recover grayscale-antialiased coverage; the layer is only redrawn when the set of strings changes.
- Note on `cnc-ddraw` (discarded): `hergloria.exe` hosts a hidden `TMediaPlayer` child control on its Delphi `TForm`, causing `cnc-ddraw` scaling issues; replaced completely with our self-contained `ddraw.dll`.

### 4. Dual text rendering pipeline & DPI scaling (`verified`)
- All in-game bitmap-font text passes through exactly two wrappers: `0x0051D00C` (large, size 12) and `0x0051D174` (small, size 8).
- Both check `[0x0054ADA3]` (custom font flag) and `[0x0054ADB8]` (Korean flag). When `[0x0054ADA3] == 0`, both fall back cleanly to Delphi `TCanvas.TextOut` (`0x0041A8BC`) -> Win32 `gdi32!ExtTextOutA`.
- On High-DPI Windows displays (125%/150%/200%), Delphi inflates 12pt/8pt font heights to 24–32px, causing overlapping dialogue lines. `Hook_CreateFontIndirectA` normalizes `lfHeight` to 96 DPI and clamps every game font to 14px `ANTIALIASED_QUALITY` `GB2312_CHARSET`, using the bundled private font `data\gloria_font.ttf` (LXGW WenKai Mono GB Screen, SIL OFL 1.1) or `Microsoft YaHei` as fallback.
- Light text drawn through `ExtTextOutA` / `DrawTextA` gets an 8-way 1px black outline; TMenu items are re-centered (`UX_MenuCenterItems`).
- Borland Delphi 5 PE sets `OriginalFirstThunk = 0`, so `FirstThunk` holds resolved runtime pointers by `DllMain`; IAT hooks must patch verified exact IAT VAs directly rather than walking `FirstThunk` as name RVAs.
- Runtime UI dictionary (`data\ui_zh_cn.tsv`) translates `hergloria.exe` Korean strings at GDI measure/draw time without modifying internal keys or risking fixed-buffer overflow.
- Sentences the exe joins at run time (fixed head + name(s) + josa from `0x00516B1F` 을/를 / `0x00516BAC` 으로/로 + fixed tail, e.g. `0x00493347` cooking result, `0x00480B72` buy prompt, `0x004FB31F` item use, `0x00510FF6` GP gain) are never in the dictionary as a whole. `TranslateComposite` matches head/tail, strips the josa, translates the middle (comma lists joined with `、`); unknown `<name><josa>` tokens fall back to the name without the josa. Previously the untranslated pieces were decoded as GBK, which showed as mojibake.

### 5. Focus-loss termination, Indeo AVI, MCI & CD3 BGM (`verified`)
- `Opening.avi` uses 1994 Intel Indeo 3.2 (`IV32`), removed from Windows 10/11; `0x00478CEC` (`PlayOpeningAVI`) enters an infinite `TMediaPlayer.GetMode` loop raising `No MCI device open`. Patched to return immediately.
- `TMediaPlayer.CheckIfOpen` (`0x004663C8`) raises Delphi `SNotOpenErr` (`No MCI device open`) before calling `mciSendCommandA`. Patched at `0x004663CF` (`75 17` -> `EB 17`), alongside `winmm!mciSendCommandA` IAT hook.
- `FormDeactivate` (`0x0047C1F4`) calls `Application.Terminate()` on focus loss in mode 0; `FormKeyDown` (`0x0047C221`) sets an abort flag on `VK_MENU` (`Alt`). Both patched (`0x0047C1FE`, `0x0047C225`) and verified in-game.
- CD3 contains 23 Red Book CD-Audio tracks (`Track 02`..`Track 24`, `mode=0xA9`, 2448-byte sectors). `PlayBGM` (`0x00478A70`) is redirected to play local `music\track%02d.mp3` / `.wav` via `mciSendStringW`.
- `SMSound.dll!mmioOpenA` (IAT RVA `0x0004365C`) is hooked to convert CP949 Korean `.wav` paths to UTF-16 `mmioOpenW`.

## Runtime executable patch record (`version.dll` in-memory, verified before write)

Target: `hergloria.exe` **v4.0.3** (SHA-256 `f53cd71ac0a49e28767a681e74fd6fc983fdf5bc97e44d30721dee3fc19e69ed`), shipped in the package. The CD v4.0.0 exe (`13fb74e2…`) is replaced on install; its addresses are in git history before the 4.0.3 port.

| Patch ID | VA | Expected Bytes | Replacement | Purpose |
|---|---|---|---|---|
| `NoCD_BgmOptionPause` | `0x004527B0` | `53 8B D8 80 BB` | `E9 <rel32>` | `TMediaPlayer.Pause` (only called by the BGM on/off option, the in-game system menu and save loading): stop the local BGM. Original raises `EMCIDeviceError` when the CD player is not open, aborting e.g. loading a save made with BGM off |
| `NoCD_BgmOptionResume` | `0x00452890` | `53 56 51 8B D8` | `E9 <rel32>` | `TMediaPlayer.Resume`: restart the last requested BGM track if the BGM option is on |
| `Compat_SkipMciCheckOpen` | `0x00452107` | `75 17` | `EB 17` | Prevent Delphi `TMediaPlayer` `No MCI device open` exception |
| `NoCD_DisableDriveScan` | `0x00513124` | `55 8B EC` | `33 C0 C3` | Return 0 from `FindCDDrive` (true No-CD) |
| `NoCD_HookLocalPlayBGM` | `0x00513214` | `55 8B EC 83 C4` | `E9 <rel32>` | Redirect `PlayBGM(track)` to local `music\track%02d` player; honours the BGM option (config +0x0F) like the original, `track` outside 1..27 = stop |
| `Compat_SkipIndeoAVI` | `0x00513528` | `55 8B EC` | `C3 90 90` | Skip unplayable 1994 Indeo 3.2 `Opening.avi` |
| `NoCD_SkipMciNotify` | `0x0051368C` | `53 56 8B` | `C3 90 90` | Disable legacy MCI `MediaPlayerNotify` polling |
| `Compat_NoDeactTerminate` | `0x00516A52` | `75 08` | `EB 08` | `FormDeactivate` in mode 0: skip the state change (4.0.0 called `Application.Terminate()` here) |
| `Compat_NoAltKeyAbort` | `0x00516A6D` | `75 10` | `EB 10` | Ignore `VK_MENU` (`Alt`) abort flag in `FormKeyDown` |
| `NoCD_BypassCD2Check` | `0x00518AE3` | `72 4B` | `EB 4B` | Bypass CD-2 presence check (`jb` -> `jmp`) |
| `Font_DisableBitmapCfg` | `0x00518B3E` | `C6 43 03 01` | `C6 43 03 00` | Set `g_config.useCustomFont = 0` |
| `Font_ForceGDI_Large` | `0x00502BA4` | `74 37` | `EB 37` | Always route large text to GDI `TCanvas.TextOut` |
| `Font_ForceGDI_Small` | `0x00502D0C` | `74 37` | `EB 37` | Always route small text to GDI `TCanvas.TextOut` |
| `UX_HidePointerSpriteEx` | `0x0050B358` | `55 8B EC 83 C4 E4` | `E9 <rel32> 90` | Sprite draw (`ret 8` variant): skip the pointer sprite at the cursor position in keyboard mode |
| `UX_HidePointerSprite` | `0x0050B7A4` | `55 8B EC 83 C4 E8` | `E9 <rel32> 90` | Sprite draw (`0x0047F888` field pointer, `0x004FC494` battle pointer): skip the pointer sprite in keyboard mode |
| `UX_MenuCenterItems` | `0x005030F7` | `E8 7C FA FF FF` | `E8 <rel32>` | Wrap TMenu item draw call to center labels |
| `UX_OptionMenuCapture` | `0x0050578E` | `E8 B9 EE FF FF` | `E8 <rel32>` | Capture the Option menu choice |
| `Compat_SafeLoadOption` | `0x00505FA8` | `E8 2F E5 FF FF` | `E8 <rel32>` | After `LoadOption`, reset game mode (config +0x11) to title (original bug: saving in-game stores mode 2 in `Option.set` and the next launch crashes) |
| `UX_OptionMenuStayLoop` | `0x00506739` | `E8 42 F0 FF FF` | `E8 <rel32>` | Stay in the Option menu after changing a setting |
| `UX_EscClosesStatus` | `0x0047075D` | `E8 1A 8C 09 00` | `E8 <rel32>` | Cursor read of the status/inventory modal loop (`0x00470708`, state byte `[[0x005443A4]+0xCD8]`): marks the loop as active. ESC in state 6 (status, EXIT = button 2, `Bounds` at `0x0054ABE4`) or states 4/12 (character screens, id -1, `Rect` at `0x0054AA3C`) is swallowed and replayed as one click on EXIT: the next `GetCursorPos` returns the button centre and the next `GetAsyncKeyState(VK_LBUTTON)` (IAT `0x006446C0`) returns `0x8001` |
| `UX_ClickCharacterBody` | `0x004AC47E` | `E8 41 29 FD FF` | `E8 <rel32>` | Field click `PixelToTile` (`0x0047EDC4`): hit-test the cursor against the character sprites drawn in the last frame (topmost first, opaque pixels with a 2 px margin, player excluded); a hit selects that character's tile. A miss marks the click as "no character" and, if the floor under the cursor still belongs to a character's tile, moves it to the nearest free tile |
| `UX_ClickNoSnapOnMiss` | `0x004AC618` | `E8 DB 08 FD FF` | `E8 <rel32>` | Gate of the engine's "snap to a character just below the clicked tile" search (`0x0047CEF8`): returns 1 (skip) after a "no character" click |
| `UX_ClickNoBumpOnMiss` | `0x004ADA05` | `E8 3A F7 FC FF` | `E8 <rel32>` | Single-click step: layer-2 test of the next tile (`0x0047D144`); after a "no character" click an occupied next tile ends the click instead of walking into (and talking to) that character |
| `UX_TrackCharSprite1..5` | `0x0048D8E2`, `0x0048DA34`, `0x0048E233`, `0x0048E385`, `0x0048E46F` | `E8 <rel32 to 0x004804C0>` | `E8 <rel32>` | Field render loop's draw-character calls: record the body sprite (frame index from `0x00480340`, sprite `[[0x551610]+0x9F4+i*4]`, position as computed by `0x004804C0`) before drawing |

All 28 sites are verified against expected bytes before any memory write; a single mismatch skips every patch and IAT hook (the game then runs unmodified). At load the hook also sets the working directory to the exe folder and creates `savedata\` (the engine uses relative paths and never creates it). The `SMSound.dll!mmioOpenA` IAT hook is applied only when the slot holds the real `mmioOpenA` or the DLL is the known 304,640-byte build.

Rollback: run `uninstall_patch.bat` (restores `backup_orig_sm\*.sm` and `backup_orig_data\*`, deletes the DLLs, UI dictionary and font).

## Build pipeline notes

- `locales/zh-CN/*.tsv` are the committed translation catalogs and the baseline for every build. `work/translated` (local, not committed) only adds or overrides entries; `tools/build_full_patch.ps1` writes the merged result back, sorted, so a fresh clone can rebuild the full patch without `work/`.
  - `ui_zh_cn.tsv` (runtime UI dictionary), `scripts_zh_cn.tsv` (`.sm` dialogue), `disc_zh_cn.tsv` (NPC hover `Discription <...>`), `plain_zh_cn.tsv` (credits/title `.sm`), `shop_zh_cn.tsv` (shop descriptions). The last three are created on the first local build that still has `work/`.
- `build_full_patch.ps1` checks the `hergloria.exe` SHA-256 against the manifest, wipes `build/full_patch`, then calls `build_images.ps1`. Original `.sm` scripts and images are read from `work/orig_game`, which `tools/extract_orig_game.ps1` extracts from the CD2 image (`Setup_CD2.exe` is an InstallFactory archive: `IFFH` entries, raw deflate) automatically on the first build. Only when no CD2 image is available does it fall back to `<game>\backup_orig_sm` / `backup_orig_data` / `data`, which must then be unpatched.
- Localized pictures (`assets/localized/*.png`, 20 files: main/battle menus, world map, 9 town cards, developer/sword/cook/game-over/credits) are the original artwork with only the Korean lettering removed (OpenCV inpainting; FSR for the faint menu text, pre-cleaned plates in `assets/town_clean_*.jpg` only as sketch texture under old text) and Chinese redrawn in the original lettering style (Gulim-like 12px bitmap text on menus, yellow outlined glow on town cards, engraved labels on the map). They are produced by `tools/localize_images/make_all.py` (dev only: Python + pillow/numpy/opencv-contrib, Noto CJK + WenQuanYi fonts); `build_images.ps1` only converts them to 24-bit BMP / JPEG.
- `src/gloria_setup/GloriaSetup.cs` + `SetupUI.cs` (C# 5; the UI is a custom-drawn Material 3 Expressive window on plain WinForms/GDI+ with spring motion, no dependencies; compiled by `build_full_patch` with the .NET Framework 4 `csc.exe`) is the one-click installer: it reads `SETUP_G.EXE` (CD1, 1,687 voice/SFX WAVs + opening AVI) and `SETUP_C.EXE` (CD2, exe + `data\`) straight from the disc or image (ISO9660 inside raw 2448/2352 or cooked 2048 sectors; `.cue` tracks), unpacks the InstallFactory entries with their CP949 names, rips CD3 audio (`.mds` track table, `.cue`, or `IOCTL_CDROM_RAW_READ` on a drive) to `music\trackNN.wav`, then copies the patch with the same backups `install_patch.bat` makes. The original installers only add a desktop shortcut, an unused `HKLM\Software\byulbram\hergloria` value and `linker*.exe` "insert next CD" dialogs, so none of that is reproduced except the shortcut.
- `patch_new_files.txt` lists data files the original game does not have; `install_patch.bat` never backs those up and `uninstall_patch.bat` deletes them.
- `.sm` text is written as GBK (CP936); the game passes the bytes through unchanged and `version.dll` decodes them as CP936 at draw time.

## Known limitations / to verify in-game

- `version.dll` forwards its exports to `C:\Windows\System32\version.dll` (absolute path); Windows installed on another drive is not supported.
- Opening movie (Indeo 3.2) is skipped, not re-encoded.
- BGM requires `music\track02.wav`..`track24.wav` extracted from the user's own CD3 image; without it the game is silent.
