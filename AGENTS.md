# Working on MultiAudio Nouva

## Product and scope

Read [README.md](README.md) for listener workflows, [PRODUCT.md](PRODUCT.md) for the brief, [DESIGN.md](DESIGN.md) for the built visual system and [native development](docs/native-development.md) for test commands and timing details.

Keep native UI work grounded in the Windows renderer, hit targets and accessibility checks. Impeccable is optional for a requested design review. It is not part of the build, release or default Windows verification process.

The primary application is the native Windows x64 tray app in `native/`. Build with C++20, Windows SDK APIs and the statically linked runtime (`/MT`). Keep the executable usable on its own. There is no embedded Chromium, WebView, NAudio, .NET host, web server, driver installer or external asset directory in this application. Keep browsers and sign-ins in the user's normal application.

The C# projects, historical browser assets, `MultiOutputAudioTester.sln` and original packaging scripts are the [Astra/WPF fallback](WebUI/README.md). They share one legacy config. The native profile is separate. Preserve the fallback when working on native behavior. [Known fallback issues](docs/astra-backend-review.md) explain why the implementation diverged.

## Find the right seam

| Work | Start here |
| --- | --- |
| Model, route validation, timing and automatic picture estimate | [model.hpp](native/src/model.hpp) |
| First launch, routing draft, layout and installation help | [setup.hpp](native/src/setup.hpp), [surface.hpp](native/src/surface.hpp), [illustrated guide](docs/first-steps.md), [offline guide](packaging/FirstSteps.html) |
| Capture, render, device events, room measurement, retry and shutdown | [audio.cpp](native/src/audio.cpp), [wasapi.hpp](native/src/wasapi.hpp) |
| Shared timeline, sample-rate conversion, drift, clicks, chirp matching and picture budget | [dsp.hpp](native/src/dsp.hpp), [dsp.cpp](native/src/dsp.cpp) |
| Profiles, import and atomic writes | [settings.cpp](native/src/settings.cpp) |
| Command line, tray lifetime, interaction and keyboard | [main.cpp](native/src/main.cpp), [widget.cpp](native/src/widget.cpp) |
| Layout, painting, hit targets, screen reader interface | [surface.cpp](native/src/surface.cpp), [accessibility.hpp](native/src/accessibility.hpp) |
| Window selection, capture, GPU buffering, full screen and mouse input | [viewer.cpp](native/src/viewer.cpp), [viewer_input.hpp](native/src/viewer_input.hpp) |
| Build, package and version | [build-native.ps1](scripts/build-native.ps1), [publish-native.ps1](scripts/publish-native.ps1), [app.rc](native/src/app.rc), [app.manifest](native/src/app.manifest) |

## Engineering constraints

- The UI submits settings and reads snapshots. Keep endpoint COM objects on their owning worker. Device notification callbacks signal the coordinator. Avoid allocation, locks, blocking I/O and logging in the sample loop.
- Keep a single source timeline and independent render cursors. Treat all frame positions as absolute across ring wraps and new epochs. Clock values use 100 ns units. Gains use whole percentages at the UI boundary. Label milliseconds, microseconds, Hz and ppm clearly.
- Keep healthy outputs running during a disconnection. Preserve selected IDs, aliases, gains and delays. A temporary reference must not overwrite the preference. Reject duplicate outputs and direct feedback.
- Setup uses a centered, monitor-scaled window. Keep Mix compact. Draft edits stay separate until Save. Never pick a microphone implicitly, change Windows defaults or enable playback on Finish. Include Skip, Back, tray replay, `--setup` and Ctrl + G in interaction checks.
- The header and tab rail stay reachable at small sizes. Share hit regions between drawing, pointer handling, keyboard navigation and MSAA. Test negative arguments as well as positive ones. Use the native renderer for screenshots and fixtures with invented device names.
- Allow microphone checks and window capture only through explicit user choices. Keep signals and picture frames in memory. Stop cancels pending checks. A saved mic selection does not grant permission to enable monitoring at startup.
- "Over player" is passive. Keep it aligned with the selected source client and directly above that source in the window stack. Windows handles input. Never repost a click from this layer. Only "Separate viewer" forwards mouse messages using the displayed picture bounds and the selected source or its same-process children. Keep Shift + right-click and F11 for that separate window. Never inject global mouse input or forward to an arbitrary window behind the viewer.
- Preserve native overlay pixels through capture, history and the client crop. Reduce cadence within the memory budget before scaling, and report any scaling in Picture. Use the synthetic one-pixel pattern in `-TestViewer` to verify the swap buffer. Window dimensions alone cannot establish image fidelity.
- Protect older settings. A first-run import only reads the legacy file. A custom `--config` never imports. Do not overwrite unsupported native files. Session-only state, including live alignment, must stay out of the saved profile.
- Use straight double quotes for quotations and straight apostrophes for contractions.

## Test and deliver

Run from the repository root on Windows. Start with `.\scripts\build-native.ps1 -TestsOnly`. A normal build with `-Test` also verifies direct Windows DLL imports. Add tests for changed behavior. See [the test matrix](docs/native-development.md#verification) before opting into visible desktop or virtual endpoint checks.

- `-TestWidget` uses an isolated fixture, the interactive Explorer desktop and a disposable launch job. It tests real MSAA controls, saves and shutdown. `-TestViewer` opens a temporary synthetic source and viewer. Avoid disrupting a user in the middle of a presentation.
- `-TestVirtual` requires the named VB-Audio test endpoint. It fails if unavailable and skips loopback on a busy cable. Never substitute a real speaker, microphone or default device to get a green run. Keep hardware listening, real sleep and acoustic results separate from simulated and muted evidence.
- `-SpeakerLoadProfile <path>` is a separate opt-in [load test](native/tests/speaker-load.cpp). It opens the saved VB-CABLE source and named physical outputs with zero test gain. It adds sustained CPU load and short bursts. Run it only for requested hardware checks. Keep the listener's session and profile intact. Report queue spread separately from microphone measurements.
- Use a unique writable `--config` in scratch for manual checks. Quit that specific instance with the same config path. Do not run fallback API tests against someone's active profile.
- `.\scripts\publish-native.ps1` builds the one-file ZIP. `-Installer` also uses Inno Setup 6. Neither option publishes externally. Keep version resources and release notes consistent. Verify the extracted portable executable and report which checks actually ran.
- Use [the installation smoke test](scripts/test-native-install.ps1) only with trusted local builds on an account without a native installation or matching Start menu group. It exercises the real per-user installer and uninstaller. Choose `-OutputDirectory` on the publisher to avoid overwriting a running copy.
- For a tool that must survive terminal or agent teardown, use an independent launch mechanism. Nouva supports `--independent --tray` via Explorer. Verify fresh output after parent/job teardown, check the bounded log, and document the matching `--quit` command. Never assume that a hidden process is independent.

## Workspace care

Use the checkout the user selected and their configured scratch and cache locations. The native scripts use the system temporary directory. Check its resolved location on a new machine.

Inspect `git status --short` first. Existing concepts, generated assets, old packages and unrelated untracked files may belong to the user. Clean up only files you created, with verified absolute targets under the intended scratch directory. Keep build outputs in `dist\native`. Leave no object files, test profiles, captures, recording dumps or background tests in the workspace. Use PowerShell literal paths for cleanup and check for junctions before a recursive removal.

After changes, run `git diff --check` and review untracked source and docs too. Keep user instructions, behavior, command examples, screenshots and the hardware test record consistent.
