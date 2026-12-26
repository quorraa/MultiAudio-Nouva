# MultiAudio Nouva

<!-- impeccable:product-schema 1 -->

## Platform

Native Windows desktop, x64. The primary app lives in the notification area. It must run without a .NET runtime, an installed C++ redistributable, an embedded browser, or third-party audio libraries. The previous Astra and WPF hosts remain available separately.

## Users and purpose

Someone listening to music on a Windows PC wants one source on several speakers. They change volume, timing and devices while other things remain open. Sometimes the same speakers play the sound of a video. The job is to keep listening while making a small correction from the system tray.

## Operating context

- Help a new listener get from download to their first working mix. Size the guide to the desktop, show exactly which end of a virtual cable to select, offer a driver-free route and let them test speakers one at a time. Keep it skippable and available again from the tray.
- Prioritize low added delay and uninterrupted playback on healthy outputs when a speaker sleeps, reconnects or is replaced.
- Make the source, transport, master gain, each speaker's volume, mute and delay easy to reach together. Keep tuning and diagnostics within the widget.
- Let a user select a browser or player and delay its picture in a separate native viewer. Send clicks on the picture immediately to that window so the listener can control playback while watching. Keep sign-in, typing and updates in the original application. Show the automatic delay estimate and allow fine adjustment.
- Support mixed wired and wireless endpoints, including a virtual cable feeding three physical outputs at different sample rates. Measure timing at the listening position. Everyday playback should work with saved delays and the room microphone off.

## Product principles

1. A missing speaker keeps its identity and settings. Its absence must not stop the others.
2. A timing estimate, an applied delay and an acoustic measurement answer different questions. Label them distinctly.
3. Opening the widget should be enough to make a routine adjustment. Closing it should leave the session alone.
4. Capture only what the listener chooses. Keep audio and video local and make stopping explicit.
5. The earlier interfaces are references for functionality. The tray experience has its own layout.
