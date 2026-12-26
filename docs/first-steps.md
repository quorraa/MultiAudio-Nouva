# First steps with MultiAudio Nouva

**[Download the Windows installer](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.3/MultiAudioNouva-1.1.3-win-x64-setup.exe)** · [Portable ZIP and checksums](https://github.com/quorraa/MultiAudio-Nouva/releases/tag/v1.1.3) · [All controls](../README.md)

Use Windows 10 version 2004 or newer, or Windows 11, on an x64 PC. Connect your speakers and lower their volume. The examples below show two speakers called "Desk monitors" and "Living room". Your device names will be different.

**[Download the 1:55 setup video (MP4)](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.0/MultiAudioNouva-1.1.0-setup-guide.mp4)** · [English captions (SRT)](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.0/MultiAudioNouva-1.1.0-setup-guide.en.srt)

The video includes spoken instructions, visible captions and chapters. For Loopback, start at **0:20**. For VB-CABLE, start at **0:33**, or **0:49** if the driver is already installed. Speaker tests start at **1:10**. To restore your player's usual output, jump to **1:47**.

## Install and open

1. If Nouva is running, right-click its reel icon beside the clock and select **Quit Nouva**. The installer keeps your settings.
2. The installer is unsigned. To check your download, run `Get-FileHash .\MultiAudioNouva-1.1.3-win-x64-setup.exe` in PowerShell from the download folder. Compare the hash with the installer entry in [SHA256SUMS.txt](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.3/MultiAudioNouva-1.1.3-SHA256SUMS.txt).
3. Run **MultiAudioNouva-1.1.3-win-x64-setup.exe** and select **Next**. Both shortcuts are optional. Sign-in launch opens Nouva quietly in the tray. Select **Next** again to install. Keep **Open Nouva** checked, then select **Finish**. Start also has **Nouva first steps** for offline help.

Prefer the portable edition? Extract the ZIP and double-click **MultiAudioNouva.exe**. It opens the same guide and uses the same profile.

The guide opens on a fresh profile. If you see Mix, your PC already has settings or Nouva imported a complete Astra mix. Stop playback and press **Ctrl + G** in the widget to open setup. You can also right-click the tray icon and select **Setup guide**. Check the hidden icons beside the clock if you can't see the reel.

## 1. Choose one source

| What you want | Choose | What to do |
| --- | --- | --- |
| Test speakers right now | **Test tone** | No extra software needed. After setup, Play produces a continuous tone until you press Stop. |
| Hear music on an extra speaker | **Loopback** | Choose the device your player already uses. Add a different output in the next step. |
| Control timing on every speaker | **VB-CABLE** | Route your player through a virtual cable as shown below. |
| Hear a line input or audio interface | **Input** | Pick the recording device yourself. Use headphones with a microphone to avoid feedback. |

### Use Loopback without a driver

Start your music. Under **Loopback**, pick the Windows playback device you hear now. It keeps playing directly, so it can sound ahead of the speakers you add in Nouva. For example, if your desk speakers are playing, choose them as the source and add your living room speakers in step 2.

![Loopback selected with Desk monitors as the current playback device](screenshots/native/setup-loopback.png)

### Give Nouva control of all speakers with VB-CABLE

If **VB-CABLE** says it isn't connected, select **Get VB-CABLE**. Nouva opens [VB-Audio's official download page](https://vb-audio.com/Cable/). The cable is a separate, optional driver. Extract the Windows ZIP, run the x64 setup program as administrator, install the driver and restart Windows. Reopen Nouva and choose **VB-CABLE**.

1. Play music in your browser or player so it appears in the Windows mixer.
2. Select **Open volume mixer**. Under **Apps**, expand your player and set its **Output device** to **CABLE Input**. On Windows 10, look for **App volume and device preferences**. If the app offers its own output selector, you can use that instead. If Windows already plays to CABLE Input, leave your player on Default.
3. Return to Nouva with **Alt + Tab**. Verify that **In Nouva** shows **CABLE Output**. The cable gets audio at its Input and delivers it from its Output. It's normal for music to go quiet until you press Play in Nouva.

![The setup guide shows CABLE Input in the player and CABLE Output in Nouva](screenshots/native/setup-source.png)

Only change the player you intend to route. Leave Windows "Listen to this device" off for the cable. If you use a different cable pair, match the same letter or name at both ends.

## 2. Pick and test your speakers

Select **Choose speakers**. Check each physical device you want to hear. **Test** plays one short tone through a checked speaker. Turn down the volume first. A muted or silent speaker has Test disabled. Connect missing devices in Windows and select **Refresh devices**. If an existing output is now your source, uncheck it or go back to choose another source.

![Two selected speakers with separate Test buttons and an unchecked pair of headphones](screenshots/native/setup-speakers.png)

## 3. Save and listen

Select **Review setup**. Check the source, speaker names and master volume. **Back** keeps your draft. **Skip setup** discards the draft and returns to Mix. Any changes you made in Windows stay in effect.

![Review page listing source, outputs and the initial master level](screenshots/native/setup-review.png)

Choose **Save and open Mix**. Start music, then press **Play** in Nouva. New blank setups start with Master at 20%. Raise it gradually. You should see the input meter move and an active count for the connected outputs. With Test tone, press **Stop** when you're done and reopen the guide to set up music.

Click the tray icon to hide or show the compact mixer. Hiding the widget leaves sound playing. **Stop** stops Nouva's sound. The original device still plays in Loopback mode. **Quit Nouva** exits the app.

For video, open **Picture**, leave **Over player** selected and choose your browser or player with **Choose a window**. Use YouTube's own full-screen button. See [Watch a delayed picture](../README.md#watch-a-delayed-picture) for player controls and lip-sync adjustments.

## If you hear silence, an echo or a delay

| Symptom | First check |
| --- | --- |
| No input meter movement | Confirm the player is playing. Check both ends of the cable or match the current Windows output to the Loopback source. Some players need to be reopened after a device change. |
| The meter moves, but one speaker is quiet | Check Master, Dim, mute, solo, Windows device volume and power. **Activity** shows offline devices and retries. |
| Music plays twice | Check Windows "Listen to this device" and any direct speaker output. Loopback intentionally keeps the original device playing. |
| One speaker is late | In **Timing**, enable **Play clicks**. Add delay in Mix to the speaker you hear **first**. For measured delays, see [Match the speakers](../README.md#match-the-speakers). A room check is optional and requires microphone permission. |
| Save failed | Check the folder's permissions and free space, then select **Retry saving**. A damaged or newer settings format is protected from overwrites. |

**To undo the cable route**, change the player's output back to **Default** or a physical speaker in Windows Volume mixer. If you changed the Windows default too, restore it under **System > Sound**. Then quit Nouva. Uninstall through Windows **Settings > Apps**. Nouva leaves its profile in `%LOCALAPPDATA%\MultiAudioNouva` and leaves any separately installed audio driver in place.
