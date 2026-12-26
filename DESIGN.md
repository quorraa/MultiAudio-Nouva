---
name: "MultiAudio Nouva"
description: "Windows tray mixer with a dark transport strip and ruled speaker controls."
colors:
  blue: "#224DCA"
  blue-hover: "#163AAA"
  pressed: "#E3EAFB"
  orange: "#FF8058"
  orange-hover: "#FF9E7E"
  green: "#13705E"
  mint: "#80E3BF"
  red: "#AD391F"
  alert-fill: "#FFE4DA"
  ink: "#172239"
  paper: "#FAF9F5"
  white: "#FFFFFF"
  secondary: "#536178"
  muted: "#B9C6DA"
  dim-text: "#707A89"
  line: "#DCDEDC"
  soft: "#ECEEEA"
  footer: "#F0F1ED"
  track: "#C9D0D6"
  master-track: "#52607A"
  meter-rest: "#D6DAD9"
  meter-rest-dark: "#43516B"
  transport-disabled: "#35425A"
  matte: "#101621"
typography:
  wordmark:
    fontFamily: "Segoe UI"
    fontSize: "23px"
    fontWeight: 700
  picture-time:
    fontFamily: "Segoe UI"
    fontSize: "22px"
    fontWeight: 600
  master-value:
    fontFamily: "Segoe UI"
    fontSize: "16px"
    fontWeight: 600
  transport:
    fontFamily: "Segoe UI"
    fontSize: "15px"
    fontWeight: 700
  title:
    fontFamily: "Segoe UI"
    fontSize: "15px"
    fontWeight: 600
  device:
    fontFamily: "Segoe UI"
    fontSize: "14px"
    fontWeight: 600
  delay:
    fontFamily: "Segoe UI"
    fontSize: "13.5px"
    fontWeight: 600
  control:
    fontFamily: "Segoe UI"
    fontSize: "13px"
    fontWeight: 600
  body:
    fontFamily: "Segoe UI"
    fontSize: "13px"
    fontWeight: 400
  helper:
    fontFamily: "Segoe UI"
    fontSize: "12.5px"
    fontWeight: 400
  label:
    fontFamily: "Segoe UI"
    fontSize: "12px"
    fontWeight: 500
  tab-active:
    fontFamily: "Segoe UI"
    fontSize: "12px"
    fontWeight: 700
  status:
    fontFamily: "Segoe UI"
    fontSize: "11.5px"
    fontWeight: 600
  editor:
    fontFamily: "Segoe UI"
    fontSize: "15px"
    fontWeight: 400
rounded:
  solo: "4px"
  focus: "5px"
  control: "6px"
  transport: "7px"
spacing:
  trim-gap: "6px"
  pair-gap: "8px"
  inset: "18px"
  line-step: "23px"
  log-step: "32px"
  health-step: "51px"
  route-step: "86px"
components:
  transport:
    backgroundColor: "{colors.orange}"
    textColor: "{colors.ink}"
    typography: "{typography.transport}"
    rounded: "{rounded.transport}"
    width: "103px"
    height: "34px"
  transport-hover:
    backgroundColor: "{colors.orange-hover}"
    textColor: "{colors.ink}"
  transport-disabled:
    backgroundColor: "{colors.transport-disabled}"
    textColor: "{colors.muted}"
  button-primary:
    backgroundColor: "{colors.blue}"
    textColor: "{colors.white}"
    typography: "{typography.control}"
    rounded: "{rounded.control}"
  button-primary-hover:
    backgroundColor: "{colors.blue-hover}"
    textColor: "{colors.white}"
  button:
    backgroundColor: "{colors.soft}"
    textColor: "{colors.ink}"
    typography: "{typography.control}"
    rounded: "{rounded.control}"
  button-hover:
    backgroundColor: "{colors.pressed}"
    textColor: "{colors.blue}"
  button-selected:
    backgroundColor: "{colors.ink}"
    textColor: "{colors.white}"
  button-disabled:
    backgroundColor: "{colors.soft}"
    textColor: "{colors.dim-text}"
  audio-source:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    typography: "{typography.device}"
    rounded: "{rounded.control}"
    width: "392px"
    height: "48px"
  audio-source-hover:
    backgroundColor: "{colors.pressed}"
    textColor: "{colors.ink}"
  route-row:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    typography: "{typography.device}"
    height: "86px"
  solo-selected:
    backgroundColor: "{colors.ink}"
    textColor: "{colors.paper}"
    typography: "{typography.status}"
    rounded: "{rounded.solo}"
    width: "38px"
    height: "28px"
  mute-selected:
    backgroundColor: "{colors.alert-fill}"
    textColor: "{colors.red}"
    rounded: "{rounded.control}"
    width: "33px"
    height: "34px"
  speaker-gain:
    textColor: "{colors.blue}"
    width: "143px"
    height: "32px"
  speaker-delay:
    backgroundColor: "{colors.soft}"
    textColor: "{colors.ink}"
    typography: "{typography.delay}"
    rounded: "{rounded.control}"
    width: "149px"
    height: "32px"
  number-editor:
    typography: "{typography.editor}"
    height: "29px"
  page-tab:
    backgroundColor: "{colors.footer}"
    textColor: "{colors.secondary}"
    typography: "{typography.label}"
    width: "104px"
    height: "58px"
  page-tab-selected:
    backgroundColor: "{colors.footer}"
    textColor: "{colors.blue}"
    typography: "{typography.tab-active}"
  input-history:
    backgroundColor: "{colors.ink}"
    textColor: "{colors.mint}"
    rounded: "{rounded.control}"
    width: "380px"
    height: "75px"
---

# Design System: MultiAudio Nouva

## Overview

**Creative North Star: "Reel box index"**

The two reels identify Nouva in the Windows notification area. Open the widget and the same mark sits on a dark lid above warm white stock. The lid holds playback and master volume. Fine rules separate speakers on the sheet below.

A listener can follow a name across to its status, then move down to adjust the level or delay. The controls stay in the same columns when a device goes offline. Movement comes from the listener's input and the audio signal.

**Key Characteristics:**

- Orange transport and master gain on deep ink.
- Blue adjustments and selection marks on warm stock.
- Numbered output strips with a separate peak meter below each fader.
- Windows menus, tooltips and inline text editing.

## Colors

### Primary

Blue ink marks adjustable values, active tabs, device symbols and primary actions. Deep blue darkens a primary action on hover or focus. Pale blue highlights lighter controls and carries ordinary notices.

### Secondary

Oxide orange marks Play and Stop, the master fader, active dimming and the right reel. Light oxide highlights the transport on hover or focus. A disabled transport uses inactive slate with a light slate label.

### Signals and warnings

Use meter green on paper and mint on ink. The final three segments turn orange when lit. Alert red names a missing, retrying or blocked output. Pale peach backs the crossed speaker and the save error strip.

**The Signal Rule.** A speaker fader shows the setting. The segmented meter below it shows the peak. Silence leaves the setting in place and the meter unlit.

### Neutrals

Deep ink carries the header, the history plot, selected choices and primary text. Warm stock carries the body. Slate labels secondary details, light slate labels status on ink and white marks the master thumb. Use control gray behind ordinary buttons and a separate rail gray beneath navigation.

## Typography

DirectWrite sets Segoe UI in single lines, vertically centered in their rectangles. Device names use semibold type. Playback status and supporting numbers use smaller type than device names. Reserve the largest weights and sizes for the Nouva wordmark, transport label and prominent values.

**The Value Column Rule.** Keep units with the number. Center gain and delay in fixed fields and right-align the result column. Trim long device names with an ellipsis and keep the full name in the control label.

## Layout

Setup uses a larger, centered window. The desktop layout has a 716 by 534 DIP canvas, a 244 DIP ink sidebar and a paper work area. Scale with the monitor's usable area and DPI. Use the single-column version on narrow or portrait screens. Keep the stage title, progress and navigation visible while the body scrolls. The two-column view uses an illustrated pair of speakers, an orange current step and mint check marks. See [the setup screens](docs/first-steps.md).

The guide participates in Alt + Tab so Windows audio settings can come to the front. **Save and open Mix** and **Skip setup** return to the tray-sized, topmost tool window. The setup guide changes a separate draft, and each speaker's Test button is available only for a checked, connected and audible route.

The token suffix `px` represents one Direct2D device-independent pixel (DIP) at 96 DPI. The widget normally measures 416 by 558 DIPs. Windows places it by the notification icon within the monitor's work area. Shorter work areas reduce the height first. Width scales down when horizontal space runs out or the available height would fall below 365 logical units.

The 128-DIP lid and 58-DIP navigation rail stay fixed. The body has 18-DIP side insets, leaving 380 DIPs for a full-width control. Paired actions use two 186-DIP fields with an 8-DIP gap. Three output strips fit at normal height with no notice. Measurement, log and health rows use less vertical space.

Scroll the body with the wheel, Page Up, Page Down or the right edge. A notice takes 34 DIPs above the rail. Trim both drawing and hit targets to the remaining body. A route clipped past its heading becomes a clickable summary of name, gain and delay, or disappears if less than 23 DIPs remain.

## Elevation & Depth

Windows manages the outer frame and corner rounding where supported. Inside, the widget draws solid fills and fine rules without shadows. The history graph uses the same ink as the header. A passive picture layer follows the player's client area. The optional separate viewer centers the picture on a dark matte and preserves its aspect ratio.

**The Focus Rule.** Draw the keyboard outline inside the focused control, white on the lid and blue below it. Keep the 1.75-DIP stroke visible over the hover fill.

## Shapes

Use small rounded rectangles for buttons, a slightly larger radius for transport and tighter corners for Solo. Round line caps, circular thumbs and two joined reel outlines repeat across the controls. Direct2D draws the pictograms on a 20-unit grid. The build generates the tray icon separately at eight sizes from 16 to 128 physical pixels, with cream and orange rings on ink.

## Components

### Transport and navigation

Play becomes Stop in place during playback or measurement. Dim reduces output to a tenth and changes to Undo while the master readout retains its setting. Hiding the widget leaves the session running.

Four equal tabs pair a pictogram with a name. The current tab adds a blue top line and bold label. A green dot marks a running timing check, live sync or an open viewer on its corresponding tab. Ctrl+1 through Ctrl+4 switch pages.

### Source and speaker controls

The source selector gives the input type its own line above the device name. An empty mix offers "Add a speaker". Each populated strip pairs a numbered device selector with status, Solo and options. The lower line holds mute, gain, percentage and a delay stepper. An offline device keeps its name and controls.

The gain and picture sliders have a 4-DIP track with 8-DIP end insets. Hover or keyboard focus adds a halo to the thumb. A speaker delay changes by 1 ms per step or 10 ms with Shift, up to 2000 ms. Held step buttons repeat.

### Input and accessibility

Tab and Shift+Tab cycle through enabled controls in view. Arrows change a focused number. Hold Shift to multiply the step by ten or press Home or End to select an endpoint. Enter opens a native Windows edit field for an exact value. Enter or Tab accepts the edit and Escape cancels it. Microsoft Active Accessibility exposes names, roles, numeric values and state from the same control list used for hit testing.

### Timing and picture

Selected buffer and picture modes use white text on ink. Show arrival and confidence beside proposed delays. "Monitor only" shows possible trims and "Auto-align" reports session trims. Keep the action to stop live sync visible.

Picture emphasizes the applied delay. In "Follow speakers", the line below the fader separates the path or microphone estimate from trim. The second pair of choices controls where the picture appears. Keep both choices available before and during viewing.

Default to "Over player". The player owns the live cursor, hover, clicks, dragging, keyboard and full screen. Show "Show player" and "Stop viewer" in Picture. Offer "Stop viewer" from the tray while either mode is active.

While the layer is visible, use the single status line below the mode buttons for the stored dimensions and capture rate ceiling. Label an exact copy "Native" and any reduced image "Scaled to". Keep the applied delay above the fader and leave the picture free of status badges.

"Separate viewer" adds a resizable window and a full-screen button. Left and Right change the delay by 10 ms, Ctrl reduces the step to 1 ms and F11 toggles full screen. Shift + right-click reopens Picture. Keep the matte inactive. For browser controls that depend on genuine pointer movement, direct the listener to "Over player".

### Activity and feedback

The history plot holds 300 samples across 30 seconds. Pair the dBFS scale with mint bars and list output queue, rate correction and gaps below. A normal notice can be dismissed. A save error takes precedence and offers retry in the same space.

## Do's and Don'ts

- **Do** keep transport and master gain reachable during timing and picture adjustments.
- **Do** pair device state with words and preserve the speaker's position when it disconnects.
- **Do** test long names, four-digit delays and keyboard focus in a short work area.
- **Don't** leave an adjustable fader visible after its speaker identity scrolls away.
- **Don't** present a path estimate, a measured arrival and an applied delay as interchangeable.
- **Don't** animate a meter when there is no signal.
