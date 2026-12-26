# Astra backend review and native handoff

This review applies to the retained .NET implementation at `f50398b`. It records source inspection and controlled tests during the 1.0.0 transition. The [native tray app](../README.md) uses a separate engine. These findings still matter when running or maintaining [Astra and WPF](../WebUI/README.md).

## Findings reproduced in isolation

### Silence despite a full startup queue

[AudioOutputPipeline](../MultiOutputAudioTester/Services/AudioOutputPipeline.cs) starts at 240 ms, targets 260 ms and uses a provider with `ReadFully = true`. [AdaptiveResamplingSampleProvider](../MultiOutputAudioTester/Services/AdaptiveResamplingSampleProvider.cs) requests the available capacity of its 32,768-float scratch buffer when it needs more frames.

At 48 kHz stereo, the initial request can cover 16,384 frames, or 341.33 ms. A 240 ms preload contains 11,520 frames. The provider can fill the remaining 4,864 frames with zeros before the next real samples arrive. Those zeros become part of the resampler's private history.

A disposable regression harness used a constant 0.25 input, a 240 ms preload, and 10 ms production and consumption intervals. Its first zero appeared at 240 ms. It read 4,864 zero frames, or 101.33 ms. A control with reads bounded to the missing frames removed that gap. This isolates a buffering defect. The experiment didn't measure speaker latency or prove that every device exhibits a gap of this duration.

The native [timeline and renderer](../native/src/dsp.hpp) publish only actual source frames. Each output looks up samples around its own clock position. The [native tests](../native/tests/tests.cpp) exercise steady input at preloads from 32 through 260 ms, packet starvation, the end of delayed material and a new source generation. A fallback repair should bound source reads, account for history across calls and test fractional ratios before reducing the target.

### A device refresh can lose a saved assignment

In a disposable profile, a missing output ID disappeared after refresh and a subsequent save preserved the cleared assignment. [AudioControlService](../WebUI/Services/AudioControlService.cs) also resolves unavailable source and calibration choices to a listed input. A changed microphone may receive work intended for a different endpoint.

Keep preferred IDs separate from availability, wait for the original source, and avoid choosing a calibration microphone on the user's behalf. The native [coordinator](../native/src/audio.cpp) retains routes, subscribes to endpoint notifications, retries failed devices, reopens streams on resume and uses a temporary reference while the preferred one is unavailable.

### A successful edit can be stale or unsaved

Two independent output edits showed a lost update. One changed volume from 100 to 37. The other supplied a delay with a stale copy of the whole output and restored volume to 100. The legacy PUT contract has no revision check.

A forced filesystem failure left the earlier file intact while the host returned a successful control response and logged the error. [ConfigurationService](../MultiOutputAudioTester/Services/ConfigurationService.cs) serializes writes and protects replacement. It doesn't propagate every failure to the client. Two hosts can still write the same file independently.

Native Nouva uses a profile-specific instance guard, local edits, a debounced atomic save and an explicit retry indicator. Unsupported native settings stay untouched.

## Remaining fallback engineering work

These are source-level risks. The tests above did not prove each possible race.

1. **Serialize lifecycle changes.** [AudioEngineService](../MultiOutputAudioTester/Services/AudioEngineService.cs) can start and stop live sync without awaiting completion. Make transitions awaitable through the operation gate. Keep a generation number so an older start cannot win after stop. During shutdown await calibration cancellation, suppress restart from cleanup, then finish audio and persistence. Exercise rapid mode changes, microphone replacement and quit during calibration.
2. **Isolate recovery.** One rebuffer request can pause every output. The request, pipeline list, refill and stop paths need a consistent synchronization policy. Exercise a starving route beside a healthy one, change the reference and remove a device. Subscribe to endpoint events and retain the desired topology through refresh.
3. **Make telemetry comparable.** Add a session ID, monotonic timestamp, heartbeat, explicit units, underruns, recovery durations and correction history. REST uses camelCase and string enums. SSE uses PascalCase and numeric enums. Version changes for historical clients. Peak history cannot supply a waveform or spectrum.
4. **Measure before lowering buffers.** Fix read-ahead first. The test-tone pump adds a delay after generating each block, so scheduling overhead can accumulate. Pace from elapsed time and test under sustained load at multiple device rates. Record queue depth and physical arrival at the listening position.
5. **Test persistence and multi-client edits.** Add revision checks or field-level edits and report pending or failed writes. Simulate an unavailable path, stale PUT, interrupted replacement, shutdown during save and simultaneous hosts. Verify the file after restart.

## Hardware checks

Repeat a real unplug and reconnect, Bluetooth sleep, a Windows sleep cycle, a default-device change and a two-speaker room measurement. Record audible interruptions, mix rates, queue and correction history, and arrival differences. The [native test guide](native-development.md) separates these checks from the muted virtual and deterministic results. The [1.0.0 build record](releases/v1.0.0.md) gives the observations from this pass.
