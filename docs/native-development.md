# Native development and verification

[Run Nouva](../README.md) · [First steps](first-steps.md) · [Release checks](releases/v1.1.4.md) · [Agent guide](../AGENTS.md)

## Build

Run in PowerShell at the repository root on Windows. Use the Visual Studio Desktop development with C++ workload, x64 MSVC with C++20 support and a Windows 10/11 SDK with C++/WinRT headers. [The build script](../scripts/build-native.ps1) uses `vswhere.exe`, the default selected MSVC version and the latest suitable SDK. Minimum SDK version is 10.0.19041. It calls `cl.exe`, `rc.exe`, the linker and `dumpbin.exe`. The C++/WinRT projection comes with the SDK.

```powershell
.\scripts\build-native.ps1 -TestsOnly
.\scripts\build-native.ps1 -Test
.\scripts\build-native.ps1 -DebugBuild -OutputDirectory "$env:TEMP\Nouva-debug"
.\scripts\publish-native.ps1
```

The release build uses `/O2`, `/MT`, `/W4` and control-flow protection. The build verifies a Windows system DLL allowlist on the linked app. A debug build also emits a PDB. Keep it in a separate directory. Keep transient work on a volume with available space. The script creates a unique temporary build directory and removes that exact directory on exit. A running copy can prevent an in-place executable update. Quit that profile or select another output directory.

The [publisher](../scripts/publish-native.ps1) runs the ordinary native suite and checks that the archive contains exactly one file with the same SHA-256 as the app. `-Installer` also runs Inno Setup 6 using the [per-user setup definition](../packaging/NouvaNative.iss). No Inno component is needed when running the portable app. The installer has a separate ID, installation folder and Start menu link from Astra. Sign-in launch is optional. Close Nouva before installing an update. The per-user profile is outside the installation tree.

### Release and installation checks

Use a separate output directory when the normal build is running. The installer contains the app and [offline instructions](../packaging/FirstSteps.html). The portable ZIP contains the executable alone. The publisher writes SHA-256 sums for the packages it built.

```powershell
$release = Join-Path $PWD 'dist\native\v1.1.4'
.\scripts\publish-native.ps1 -Installer -TestWidget -TestViewer -OutputDirectory $release
.\scripts\test-native-install.ps1 -Setup "$release\MultiAudioNouva-1.1.4-win-x64-setup.exe" -Portable "$release\MultiAudioNouva-1.1.4-win-x64-portable.zip"
```

The [installer test](../scripts/test-native-install.ps1) runs real packages. Use only trusted local builds on an account with no native registration or matching Start menu group. It extracts and starts the portable app, performs a per-user install in scratch, verifies all three shortcuts and the offline guide, starts the installed app on a unique profile, reinstalls, uninstalls, checks profile retention and cleans up. Sign-in, desktop icons and interactive Finish actions stay off. Pass `-PreviousSetup` with an older native installer to check in-place migration of its original Start link. The script retains logs on failure. Check Welcome, optional tasks and Finish separately in the interactive wizard.

## Audio path

1. [The widget](../native/src/widget.cpp) owns the editable settings. [The coordinator](../native/src/audio.cpp) takes a copy of the latest intent and publishes a snapshot. It enumerates Windows endpoints on startup, after notifications, on refresh and every 15 seconds. [IMMNotificationClient](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-immnotificationclient) callbacks only signal the coordinator. Several changes can coalesce.
2. [WASAPI streams](../native/src/wasapi.hpp) open on dedicated workers in shared mode using the actual mix format. Capture, [render endpoint loopback](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording) and an elapsed-time test oscillator feed a shared stereo timeline. Loopback can receive no packets during silence. Live requests the minimum [IAudioClient3 shared period](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient3-initializesharedaudiostream) on eligible streams and falls back to ordinary shared initialization. Windows loopback uses ordinary shared mode.
3. [The timeline](../native/src/dsp.hpp) stores 1,048,576 atomic stereo frames, about 8 MiB. It has a single writer. A sequence counter publishes the valid absolute range, end timestamp, sample rate and source epoch. A reader can reuse the previous header if a writer is preempted. A returning loopback packet can confirm an elapsed silent interval up to 2,550 ms. Filling that interval preserves audio still queued on a slower device. No future samples are fabricated. The supported formats are 8-, 16-, 24- and 32-bit PCM and float32 from 8 through 384 kHz. Mono is duplicated or averaged. For multichannel endpoints the first pair is used and extra output channels are silent. There is no surround remapping.
4. Each renderer has its own fractional cursor. Its desired source position compensates for Windows endpoint padding, the common queue, the route delay and the reference's filtered clock offset. A precomputed Blackman-windowed sinc kernel filters fractional positions and downsampling. A smoothed error steers the rate by up to 2,500 ppm. Explicit delay changes crossfade when both positions are available. Gain transitions ramp over roughly 6 ms. Missing source data can drain the delayed tail, then the affected reader primes again.
5. The base target is 32, 64 or 140 ms. The common floor also considers twice the input period plus 6 ms and three times the longest opened output period plus 4 ms. Periods are rounded up to milliseconds after multiplication. The final common target is limited to 25–500 ms before adding the individual delay. A high-period endpoint can therefore raise the common target. Live can reopen streams when crossing its mode boundary.
6. Active endpoints retry initializations and stream failures with backoff from 250 ms through 8 seconds. An absent endpoint keeps its assignment. A returning output joins the current timeline. A missing preferred reference falls back to the first playing route. A new capture generation invalidates old data. Resume reopens endpoints. A single route underflow does not trigger a synchronized restart of healthy outputs.

Music and Stable request 200 ms of shared capture capacity and 120 ms of render capacity. A driver that rejects this request gets a fresh client with the ordinary shared buffer. Capacity is an upper bound. On 10 ms endpoints Music submits up to 38 ms ahead and Stable up to 114 ms. This padding is already part of the common target. The engine leaves room for at least two capture periods plus 6 ms when possible. Render lead has a floor of two output periods plus 2 ms and cannot exceed the driver allocation. Live uses its own low-latency path.

When the next capture timestamp confirms a gap of up to 2,550 ms, the writer inserts silence for the missing interval. Audio already queued for slower speakers remains valid. A large backward jump or a longer outage clears the timeline. A confirmed empty render buffer more than 4 ms past its expected end causes that reader to rejoin the intended timestamp immediately with a gain ramp. The DSP suite covers late wakes from 10 through 180 ms on three delayed readers.

Queue readings are estimates in the engine's source timeline. A gap counter includes capture overruns, missed render deadlines, losing a position or exhausting source data. A silent endpoint, a muted route and an audible speaker are different conditions. Sample rate and period come from Windows. The Activity trace is recent input peak in dBFS. Its 300 samples cover about 30 seconds.

### Acoustic timing

The manual click uses four repeating pitches at 700, 1,400, 2,800 and 4,200 Hz. The first beat in each four-second group is louder. Cues use presentation time so a silent loopback source can still be checked. An identification tone expires if an output opens too late. The meter and beat indicator cannot measure arrival in a room.

Manual room measurement requires a selected microphone and confirmation. Music fades down. Each eligible route gets a 140 ms rising sweep and a matching falling sweep 1,300 ms later. The signal covers 380 to 5,900 Hz with 14 ms raised-cosine edges and a softer high end. Narrow-band devices cap the top frequency at 42% of the lower sample rate. The manual signal peaks below 4% before master and speaker gain. Both sweeps are generated before entering the audio loop. Sample cursors track contiguous frames through small timestamp variations and re-anchor on a discontinuity or an error greater than 4 ms.

The detector searches 1,100 ms using both phases of the reference. It attenuates low-frequency rumble and looks for the first substantial arrival within 24 ms of the strongest correlation. This helps when a nearby reflection is louder than the direct sound. A weak match or a similarly strong distant response fails. The two directions must agree within 4 ms. Confidence is the weaker of the two match strengths, each computed from the root sum of squares of up to eight distinct local peaks and capped at 100%. It is a relative score. Microphone and driver delays affect absolute arrival times.

Applying multiple matches sets each measured delay to the latest matched arrival minus that speaker's arrival. Unmatched routes keep their values. A single match can update that speaker's picture estimate. The saved manual delay stays unchanged in that case.

**Live sync** is a separate opt-in session mode. Music continues while brief checks use a 1–5% probe level before mix gain, initially 2%. The first check waits for playback. A completed pass schedules another after 60 seconds. Dim, manual clicks, a missing mic and unavailable audible outputs postpone checks. Monitor only reports findings. Auto-align requires every audible speaker to match with at least 35% confidence and all resulting delays to fit the 2,000 ms limit.

For each speaker, add its measured arrival to its saved delay. The latest of those totals is the target. A temporary trim covers the difference between that target and the speaker's total. Changes smaller than 2 ms are ignored. Weak or partial readings cannot introduce a new correction. Stop live sync, stop playback or suspend to release the temporary adjustment. A level or mute change can cancel an in-flight check. Audio samples stay in process memory.

## Picture path

[The viewer](../native/src/viewer.cpp) enumerates visible, restored application windows and excludes its own process from the chooser. It rechecks the selected window's process. The [Windows Graphics Capture window API](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow) supplies a capture item. A free-threaded frame pool feeds Direct3D 11 and Direct2D. Hardware rendering is preferred and WARP is the fallback.

Frame timestamps use the same performance-counter time base as audio. At each update, present the newest available frame whose timestamp is at or before the requested deadline. Intermediate expired frames are recycled. A size change rebuilds the pool. Closing the source closes the viewer. A minimized or protected source can stop providing useful pictures. See [Microsoft's capture guide](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture) for capture behavior.

Both modes store SDR BGRA pixels and allocate history bitmaps on demand. The capture pool, swap chain and driver resources are additional. The actual frame rate depends on the source, desktop and GPU. Check HDR material on the target system.

When the source uses `MozillaWindowClass`, Nouva gives its own viewer a two-pixel corner radius. [Firefox 162's Windows occlusion tracker](https://github.com/mozilla-firefox/firefox/blob/FIREFOX_162_0_2_RELEASE/widget/windows/WinWindowOcclusionTracker.cpp#L485-L544) ignores nonrectangular windows. This lets a selected video tab continue drawing behind the viewer without changing browser settings. [SetWindowRgn](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowrgn) takes outer window coordinates, transfers ownership only on success and sends window position messages. Refit on resize and guard against reentry. Other opaque windows, minimizing Firefox or switching tabs can still interrupt video. This behavior depends on the browser version.

In Follow mode, take the largest queue plus residual arrival among audible, playing routes. Prefer a live room estimate, then a saved measurement, then the Windows stream latency. The widget smooths small changes during viewing and adds the signed trim. In Fixed mode the absolute value wins. Both clamp to 0–3,000 ms. A negative trim reduces delay. Nothing can display a frame before the original application produces it.

### Over player

The default session mode uses a [layered, mouse-transparent window](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features#layered-windows) with no activation or taskbar button. The source keeps its real input. Disable cursor capture so the delayed image contains no second pointer. Firefox [requests a mouse-leave notification](https://github.com/mozilla-firefox/firefox/blob/FIREFOX_162_0_2_RELEASE/widget/windows/nsWindow.cpp#L4886-L4903) on entry. With the pointer in a separate window, a forwarded move can trigger an immediate exit. This caused the YouTube controls to flicker.

Match the capture dimensions to [the source frame](../native/src/viewer_input.hpp), intersect with the client area and crop the rendered image by that offset. Keep the layer immediately above the source and below other windows. The source may occupy a monitor with negative screen coordinates. Hide the layer during buffering, incompatible resizes, minimization, stalls or an unavailable source. Drive the layer from the capture timer. Calling Present from its paint handler can cause an endless paint cycle.

For a native overlay, use [CopyFromBitmap](https://learn.microsoft.com/en-us/windows/win32/api/d2d1/nf-d2d1-id2d1bitmap-copyfrombitmap) twice. Copy the exact capture content into the delayed bitmap, then copy the integer client crop into the swap buffer. Neither transfer resamples the image. A windowed capture can include the title bar even though the overlay covers only the client. "Native" describes the captured window size, independent of the player's stream quality.

On configuration, use one quarter of the remaining [local DXGI budget](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_4/ns-dxgi1_4-dxgi_query_video_memory_info), bounded to 32–1,280 MiB of history pixels. Use 128 MiB on WARP or without a reading. An allocation failure can lower the ceiling for this session. [The budget calculation](../native/src/dsp.cpp) tries the original size at successively lower capture rates down to 24 fps before allowing a smaller bitmap. It preserves the delay and reports the stored dimensions and rate ceiling in Picture. For example, 444 ms reserves a 530 ms history window. At 2560 × 1440 and 60 fps that allows up to 37 bitmaps, about 520 MiB. Only occupied or recycled slots consume memory.

Choosing a different mode restarts capture on the same selected window. The tray menu can stop viewing in either mode. Switching and stopping leave the audio engine and saved calibration alone.

### Separate viewer

The movable copy retains the smaller 128 MiB history budget and 2560 × 1440 texture limits. It can sample at a lower rate and scale down for longer delays.

[PictureArea](../native/src/viewer_input.hpp) supplies the same aspect-fitted rectangle to Direct2D and the mouse handler. Only a successful presentation enables new presses. Map pixel centers from that rectangle into the original capture size, then through matching DWM frame, window or client bounds. Ignore the matte, nonclient borders, stale dimensions and hidden, minimized, cloaked or disabled sources. A resize or buffer reset invalidates the mapping.

Post mouse messages immediately to the selected window or its visible, enabled child in the same process. Skip unpressed mouse moves for Firefox. A drag stays with the initial target until button release or cancellation. Capture loss, resize and shutdown cancel the gesture. No global pointer movement, click injection, keyboard forwarding or focus handoff is required. Apps may decline posted messages. Keep Shift + right-click for the widget, F11 for the viewer and ordinary right-clicks and double-clicks for the source.

For a manual Firefox check, use a silent moving test clip in a disposable profile. In Over player, enter and leave the player's full screen. Hover, seek, open settings and check for flashing controls. Verify the displayed pixels as well as frame timing. Fresh timestamps alone can describe repeated pixels. Check physical dragging separately. In Separate viewer, check motion while the viewer covers Firefox, then resize, toggle F11 and restore. Use a synthetic source for automated tests and never inspect other tabs.

## Widget interaction

The shell host owns a notification icon and reuses one window. Mix uses a 416 × 558 DIP topmost tool window scaled to the tray monitor. A shorter desktop reduces the center viewport. The header and tab rail remain fixed. Use [the design tokens and interaction guide](../DESIGN.md) when changing row geometry.

[Setup](../native/src/setup.hpp) holds a draft independent of the saved mix. A new profile or incomplete import sets the optional schema-1 `SetupPending` flag. Existing profiles without the field default to false. Skip clears the flag and discards the draft. Save revalidates endpoints and writes the new mix atomically. A failed write leaves the draft available. A fresh `--tray` launch stays hidden until shown. `--setup` forwards to the existing instance for that profile. Setup requires playback and measurement to be stopped. Test requests only one output for a 200 ms cue, with master capped at 20% and the route's mute, solo, gain and Dim respected.

[fitSetup](../native/src/surface.hpp) sizes a centered, non-topmost window against the work area. The default desktop canvas is 716 × 534 DIPs. Narrow or portrait displays use a 416 DIP single column. Keep the translated Direct2D content, control rectangles and accessibility scale in agreement. Never serialize the setup step or uncommitted route selections.

[Surface](../native/src/surface.cpp) draws the window and the WIC fixtures from the same code. It rebuilds a list of named control rectangles on each paint. Hit testing, keyboard focus and [the accessibility provider](../native/src/accessibility.hpp) use that list. Windows obtains the provider through [WM_GETOBJECT](https://learn.microsoft.com/en-us/windows/win32/winauto/handling-the-wm-getobject-message). Dispatch actions to the window thread. Decode the packed argument as a signed 16-bit value so negative picture adjustments remain negative. Native edit fields and popup menus supply text entry and device selection.

## Verification

Use a writable, disposable directory for captures. The deterministic tests and WIC fixtures require no physical audio or microphone selection.

```powershell
$checks = Join-Path ([IO.Path]::GetTempPath()) ("Nouva-check-" + [guid]::NewGuid().ToString("N"))
.\scripts\build-native.ps1 -TestsOnly -UiChecks $checks
.\scripts\build-native.ps1 -Test -TestWidget -TestViewer
.\scripts\build-native.ps1 -TestsOnly -TestVirtual -SoakSeconds 300
```

| Switch | What actually runs |
| --- | --- |
| `-Test` or `-TestsOnly` | [DSP, settings and model suite](../native/tests/tests.cpp). Tests startup, a 90-second simulated two-clock run, rate conversion, drift, jitter, wrapping, starvation, mute, cues, room matching, video history and pointer mapping across scaled textures and margins. Includes import, Unicode, missing IDs and a failed-save fixture. TestsOnly skips the app link. |
| `-UiChecks <absolute directory>` | [Direct2D/WIC fixtures](../native/tests/surfaces.cpp) at 96, 144 and 192 DPI. Checks action names, unique controls, hit targets, clipping and reachability. Keep the directory only as long as needed for visual inspection. |
| `-TestWidget` | [Tray integration](../native/tests/widget.cpp) needs an interactive Windows desktop with Explorer. Checks first-run geometry, accessible descriptions and actions, Skip, Back, failed save, retry, replay and second launch. It can select an available speaker in the draft without invoking Test or Play. A separate inaudible fixture uses an unavailable output to test job teardown, fresh activity, edits, tabs, hide/show and graceful quit. Do not combine this with TestsOnly. |
| `-TestViewer` | [Capture integration](../native/tests/video.cpp) checks moving-bar pixels, 180 and 470 ms delays, resize, return to zero and closure. The detached window tests cover targeted clicks, hover, dragging, cancellation, margins, process identity and keyboard shortcuts. Over player tests cover Windows hit testing, stacking, disabled windows, minimize, restore and switching modes. A synthetic Mozilla window exercises 1440p and 4K, a 444 ms delay, the full 3,000 ms range at 1440p, tight memory limits and a title-bar crop. Test-only readback checks the rendered one-pixel pattern and the reported dimensions. No browser is opened. |
| `-TestVirtual` | Requires active "CABLE Input (VB-Audio Virtual Cable)". Checks silent loopback on an idle endpoint, then muted rendering, a missing preferred reference, live add/remove, delay, clicks, profile switch, resume handler and stop. Loopback is skipped if an active session already uses the cable. The muted output test still runs. No fallback to the default output. |
| `-SoakSeconds N` | With TestVirtual, samples the muted Live route for up to 3,600 seconds. Reports queue minimum, mean, maximum, gaps, retries and unavailable samples. A gap, retry, unavailable reading or queue of 80 ms or more fails this check. |
| `-SpeakerLoadProfile <path>` | [Hardware load check](../native/tests/speaker-load.cpp) using the specified native profile. Requires an active VB-CABLE recording source and at least two selected active playback endpoints. It mutes the extra streams, clears the room microphone in memory and leaves the profile and running mixer alone. |
| `-LoadStageSeconds N` | Duration of **each** of four hardware stages. Accepts 10 to 120 seconds, default 45. Requires SpeakerLoadProfile. |

The publisher accepts these desktop and virtual checks too. For a full local package run use `.\scripts\publish-native.ps1 -Installer -TestWidget -TestViewer -TestVirtual -SoakSeconds 300` on a suitable workstation. Keep the machine awake for the capture and soak checks.

### Measuring load sensitivity

Run this only when the selected physical outputs are available and the PC can spare CPU time. The test opens extra shared-mode streams. A wireless endpoint may wake. It never substitutes a default device or plays test tones.

```powershell
$profileFile = Join-Path $env:LOCALAPPDATA 'MultiAudioNouva\settings.json'
.\scripts\build-native.ps1 -TestsOnly -SpeakerLoadProfile $profileFile -LoadStageSeconds 60
```

The stages run consecutively on the same streams. Baseline and recovery have no extra workers. Sustained load uses half the logical processors. Bursts use up to three quarters for 250 ms each second. Workers run below normal priority, leave at least one logical processor free and are capped at 32. System CPU figures include other processes. The test reports mean occupancy and peak occupancy over approximately 200 ms windows.

Each observation subtracts the saved delay from each output's reported queue, then compares the longest and shortest. The test fails on missing readings, gaps, retries, a 95th percentile above 4 ms or a maximum above 12 ms. These are test thresholds for the engine. Wireless processing and room reflections are outside this measurement. For acoustic results use a separate, confirmed microphone check and keep the listening position fixed. Compare a baseline and a recovery pass before attributing a change to CPU load.

### Lifecycle and storage

An ordinary launch from Explorer is independent. From a short-lived process, `--independent --tray` hands launch to the interactive desktop [through Explorer](https://devblogs.microsoft.com/oldnewthing/20131118-00/?p=2643). The test starts the launcher suspended, assigns a kill-on-close [Windows job](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects), resumes it, waits for exit and closes the job. It then observes the correct executable for its unique profile, fresh activity and saved changes. `--quit --config "<same path>"` ends that instance. No scheduled task or service is created.

The settings profile uses schema 1. A per-profile instance guard is scoped to the local Windows session. Writes use a sibling temporary file, flush and replacement. The activity file is `<profile path>.session.log` with up to 100 recent events plus process and shutdown information. It is refreshed on changes with throttling. The manual export is separate. Keep custom test profiles in separate directories so exports cannot collide.

### Hardware acceptance checklist

- Route a known source to two physical endpoints. Try 44.1/48 kHz devices, a wired and wireless pair, and a long session. Record queue, gap counts, audible clicks and drift at each profile.
- Remove one speaker while another plays, then reconnect it. Repeat for the preferred reference, suspend/resume, Bluetooth sleep and changing the Windows default. Check that the selected source never changes silently.
- At a comfortable volume, compare clicks and confirm room checks with the mic at the listening position. Try quiet and noisy conditions. Cancel, mute and stop during a check. Confirm no unexpected restart or saved microphone file.
- Watch an unprotected lip-sync clip in the usual browser. Compare Follow, room measurement and manual trim. Resize, switch to full screen and close the original window. Record approximate visual alignment separately from frame age.
- Test high DPI on multiple taskbar positions, Explorer restart, a screen reader and a clean Windows user account. Exercise both installation and uninstallation with the previous Astra package still present.
