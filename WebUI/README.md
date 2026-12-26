# Astra and WPF fallback

Use this page to run the retained C# applications. [Nouva's main Windows app](../README.md) has its own C++ engine and tray interface. Neither fallback controls the native process.

## Choose a host

From the repository root on Windows, with the .NET 8 SDK or a compatible newer SDK and the .NET 8 Windows Desktop and ASP.NET Core runtimes available, run one of these commands.

```powershell
# Astra in the default browser
dotnet run --project .\WebUI\WebUI.csproj -c Release --no-launch-profile

# Original WPF window
dotnet run --project .\MultiOutputAudioTester\MultiOutputAudioTester.csproj -c Release
```

Astra uses ASP.NET Core and the C# audio services referenced from the WPF project. Both use NAudio 2.2.1. The existing solution builds the WPF project. Build the web host directly with `dotnet build .\WebUI\WebUI.csproj -c Release`.

[Directory.Build.props](Directory.Build.props) redirects the web host to `WebUI\artifacts\bin\Release\net8.0-windows` and intermediates to `WebUI\artifacts\obj`. Run the development host from the WebUI directory so it can find `wwwroot`, or use `dotnet run` as shown above.

Quit playback in the other hosts before switching. The two C# hosts share `%LOCALAPPDATA%\MultiOutputAudioTester\config.json`. They do not coordinate writes across processes. Native Nouva can import this file on first launch and saves separately. None of the native profile or timing changes are sent to Astra.

## Browser and routing

Astra listens on localhost. Use the URL printed on startup. It tries ports 5057 through 5080, then asks Windows for a free port. Set `MULTIAUDIO_WEBUI_PORT` to a specific port from 1024 through 65535 to pin it. Set `MULTIAUDIO_NO_BROWSER=1` to suppress automatic launch. Closing a browser tab leaves the host running. Use Ctrl+C in its terminal to stop it.

| URL | Purpose |
| --- | --- |
| `/`, `/index.html`, `/astra`, `/astra/` | Astra listening room and mixing console |
| `/legacy/` | Index of older designs |
| `/legacy/v1/`, `/legacy/v2/`, `/legacy/v3/` | Original versioned interfaces |
| `/legacy/launch/`, `/legacy/launch-neo/`, `/legacy/original/` | Archived launch pages and shell |
| `/legacy/v2-Control/`, `/legacy/v2-Dashboard/`, `/legacy/v2-Codex/`, `/legacy/v2-Tactile/` | Alternate v2 interfaces |

The original launch and version paths still resolve, including their asset links. The default page and assets are in [wwwroot/astra](wwwroot/astra). Every page on one host shares the same engine.

## Operating differences

- Select a Windows recording endpoint or use the test tone. Use an existing cable or Stereo Mix endpoint for desktop sound in this host.
- Stop streaming before refreshing devices, changing an input or test tone, assigning a device, adding an output or removing one. Fresh configurations start with three empty slots. One or more slots can be saved.
- Volume, delay, reference, master gain, mute and solo are available while playing. Speaker aliases and icon overrides are stored in `DeviceProfiles` by endpoint ID. Supported icon values are `auto`, `speaker`, `bookshelf`, `soundbar`, `portable` and `headphones`.
- The manual four-beat check cycles through four speaker pitches, with an accent at the beginning of each group. Add a little delay to the earlier speaker. The displayed beat is a source clock.
- The **Sync noise** toggle controls acoustic markers independently of clicks. Fresh sync settings are `MonitorOnly` and 1.6% marker level. Inspect both input selections before playback. The legacy host may pick an available recording device when a saved one is absent. Select **Off** to avoid automatic room monitoring.
- Choose a comfortable Windows endpoint volume before pinging or calibrating. These actions can bypass regular mix gain. Legacy calibration can write microphone captures and analysis under `%LOCALAPPDATA%\MultiOutputAudioTester\diagnostics`. Logs go to the sibling `logs` folder even with a configuration override.

See the [backend review](../docs/astra-backend-review.md) for known limitations. The [0.76.0 release record](../docs/releases/v0.76.0.md) describes the original package.

## Local API

[Program.cs](Program.cs) owns the localhost routes. [AudioControlService.cs](Services/AudioControlService.cs) serializes most commands and owns host state. [Requests.cs](Models/Requests.cs) defines the update bodies. All paths below include the `/api` prefix. Slot numbers start at 1. The host rejects mismatched browser origins.

| Method | Paths |
| --- | --- |
| GET | `/api/health`, `/api/state`, `/api/telemetry-state` |
| GET, server-sent events | `/api/events` for state, `/api/telemetry` for meters |
| POST | `/api/start`, `/api/stop`, `/api/refresh-devices`, `/api/open-config-folder` |
| POST | `/api/calibrate`, `/api/calibrate/cancel`, `/api/sync-tick/toggle` |
| POST | `/api/outputs`, `/api/outputs/{slotIndex}/mute`, `/api/outputs/{slotIndex}/solo`, `/api/outputs/{slotIndex}/ping` |
| DELETE | `/api/outputs/{slotIndex}` |
| PUT | `/api/settings`, `/api/outputs/{slotIndex}`, `/api/device-profiles` |

Normal JSON responses use camelCase property names, omit nulls and serialize enums as strings. SSE uses PascalCase names and numeric enums. A slow SSE client can miss intermediate updates. Refresh the current state when reconnecting.

Read a fresh state before writing. PUT replaces the supplied model as a unit and a stale form can overwrite another client's edit. A successful response means the change reached the in-memory model. Check the configuration file and logs if persistence matters.

| PUT resource | Request fields |
| --- | --- |
| Settings | `selectedInputDeviceId`, `selectedCalibrationInputDeviceId`, `useTestTone`, `masterVolumePercent`, `autoSyncMode`, `markerLevelPercent` |
| Output | `selectedDeviceId`, `volumePercent`, `delayMilliseconds`, `isTimingMaster` |
| Device profile | `deviceId`, `alias`, `iconType` |

## Test in isolation

Run the local regression checks from the repository root.

```powershell
dotnet run --project .\tests\AudioControlTests\AudioControlTests.csproj -c Release
dotnet run --project .\tests\SyncTickTests\SyncTickTests.csproj -c Release
node --test --test-isolation=none tests/astra_visualizer.test.mjs
```

For the HTTP checks, start a new host with a unique config path in a disposable terminal. Choose a free test port so the client cannot target a live session.

```powershell
$testFolder = Join-Path ([IO.Path]::GetTempPath()) ("Nouva-Astra-" + [guid]::NewGuid().ToString("N"))
$env:MULTIAUDIO_CONFIG_PATH = Join-Path $testFolder 'config.json'
$env:MULTIAUDIO_WEBUI_PORT = '5099'
$env:MULTIAUDIO_NO_BROWSER = '1'
dotnet run --project .\WebUI\WebUI.csproj -c Release --no-launch-profile
```

In a second terminal check the printed URL, then run `python tests/astra_api_smoke.py http://localhost:5099`. This changes test routes, exercises validation and checks Astra and the archive without starting playback. The optional `python tests/astra_sync_engine.py http://localhost:5099` changes route assignments and starts a muted virtual playback check. It requires the exact VB-Audio virtual cable endpoint and a separate, disposable, idle test host. Stop the host with Ctrl+C. Review and remove only the test files created in this run.

## Legacy packaging

The original `scripts/publish-portable.ps1` and `scripts/build-installer.ps1` target Astra 0.76.0. The installer requires Inno Setup 6. These scripts can stop matching published processes and replace files under `dist\portable` and `dist\installer`. Keep `wwwroot` alongside a published Astra executable. For the tray app use [publish-native.ps1](../scripts/publish-native.ps1), which writes to `dist\native`.

The older [WebUI cleanup](../scripts/cleanup-webui-temp.ps1) and [WPF cleanup](../scripts/cleanup-wpf-obj.ps1) scripts handle specific generated files. Review their targets before use, especially optional release or artifacts cleanup. They aren't needed for native builds.
